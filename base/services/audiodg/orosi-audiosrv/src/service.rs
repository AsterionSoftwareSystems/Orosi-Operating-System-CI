// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The service itself: its thread, its RPC interface
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! RPC threads check the caller and put requests into the queue. One thread owns the hub and works on them.
//! The functions with C names are the routines of the interface `OrosiAudio` (orosiaudio.idl) and the two calls that
//! audiosrv.exe makes when it starts and stops.

use crate::engine::{Engine, Fault};
use crate::endpoints::Endpoints;
use orosi_audio_engine::mixer::Place;
use crate::hub::{progress, Device, DeviceNumber, Error, Host, Hub, Mark, NoPin, Note, Order};
use crate::limits::{Limits, Use, Who, REQUESTS, REQUEST_SHARES};
use crate::list::{Name, LONGEST};
use crate::programs::{Left, Program, Programs};
use crate::queue::Queue;
use crate::sessions::{self, Asker, Level, News, Path, Sessions};
use crate::times::SLICE;
use crate::wire;
use core::mem::offset_of;
use core::num::{NonZeroU32, NonZeroU64};
use orosi_audio_proto::format::{Format, MAX_BYTES};
use orosi_audio_proto::layout::{EnginePage, FAULTED, INVALIDATED, PAGE};
use orosi_audio_proto::message::{Answer, Command, Flow, HandleNumber, VOLUMES};
use orosi_audio_win::caller::{give, new_guid, program_path, take_event, Binding, Caller, User, View};
use orosi_audio_win::child::Rights;
use orosi_audio_win::handle::{Event, Handle};
use orosi_audio_win::levels::Levels;
use orosi_audio_win::lock::{Lock, Once};
use orosi_audio_win::rpc::{allocate, end, free, serve, stop_listening, Connections, Interface};
use orosi_audio_win::shared::{section, Access, Shared};
use orosi_audio_win::thread::{set_priority, Priority, Thread};
use orosi_audio_win::wait::{milliseconds, wait};

/// Each ended process is noticed within this many slices, if its connection does not say so first.
const PARTS: usize = 10;
/// Ended programs that are cleaned up in one go, so that programs that come and go do not keep the hub busy.
const GONE: usize = 32;
/// While a device is being opened or closed, the engine is asked this often, in milliseconds.
const SOON: u32 = 10;

const ENDPOINT: &str = "OrosiAudio";
/// Every program may play: also restricted ones, those in an AppContainer, and those with the lowest integrity. What it may
/// do is decided for each request.
const ENDPOINT_ACCESS: &str = "D:P(A;;GRGW;;;WD)(A;;GRGW;;;RC)(A;;GRGW;;;AC)(A;;GRGW;;;S-1-15-2-2)(A;;GA;;;SY)S:(ML;;NW;;;S-1-16-0)";
const CONNECTIONS: Connections = Connections { process: 8, user: 128, weak_user: 64, all: 512 };

/// Locked only for moments and never while something else is waited for. Where both are needed, the programs are locked first.
static SESSIONS: Lock<Sessions> = Lock::new(Sessions::new());

struct System(&'static Endpoints, &'static Option<(Handle, Levels)>);

/// Handles and memory of one stream.
struct Objects {
    engine_section: Handle,
    client_section: Handle,
    page: Shared,
    event: Option<Event>,
}

impl Host for System {
    type Engine = Engine;
    type Stream = Objects;

    fn start(&mut self) -> Option<Engine> {
        Engine::start().ok()
    }

    fn ask(&mut self, engine: &mut Engine, command: Command) -> Result<Answer, Fault> {
        engine.ask(command)
    }

    fn give_levels(&mut self, engine: &Engine) -> Option<HandleNumber> {
        engine.give(&self.1.as_ref()?.0, Rights::WriteSection).ok()
    }

    fn device(&mut self, number: DeviceNumber) -> Option<Device> {
        self.0.device(number)
    }

    fn begin_pin(&mut self, engine: &Engine, number: DeviceNumber, device: &Device) -> Result<(), NoPin> {
        self.0.begin_pin(engine.child().process(), number, device)
    }

    fn pin(&mut self) -> Option<Result<HandleNumber, NoPin>> {
        self.0.pin()
    }

    fn forget_pin(&mut self) {
        self.0.forget_pin();
    }

    fn note(&mut self, what: Note) {
        self.0.note(what);
    }

    fn device_leaves(&mut self, at: usize) -> Option<DeviceNumber> {
        self.0.due(at)
    }

    fn device_closed(&mut self, number: DeviceNumber, now: u64) {
        self.0.closed(number, now);
    }

    fn end(&mut self, engine: &Engine) -> Option<u32> {
        engine.child().end();
        // so that it does not write into the page after `invalidate`; a stuck one is waited for elsewhere
        engine.child().has_ended(SLICE);
        engine.child().own_exit()
    }

    fn ended(&mut self, engine: &Engine, ms: u32) -> bool {
        engine.child().has_ended(ms)
    }

    fn make(&mut self, bytes: usize, flow: Flow) -> Option<Objects> {
        // the samples lie behind the page of the side that writes them
        let (own, other) = if flow == Flow::Playback { (PAGE, bytes) } else { (bytes, PAGE) };
        let (engine_section, client_section) = (section(own).ok()?, section(other).ok()?);
        let page = Shared::map(&engine_section, PAGE, Access::Write).ok()?;
        Some(Objects { engine_section, client_section, page, event: None })
    }

    fn give(&mut self, engine: &Engine, s: &Objects) -> Option<(HandleNumber, HandleNumber)> {
        Some((engine.give(&s.engine_section, Rights::WriteSection).ok()?, engine.give(&s.client_section, Rights::ReadSection).ok()?))
    }

    fn give_event(&mut self, engine: &Engine, s: &Objects) -> Option<HandleNumber> {
        engine.give(s.event.as_ref()?.handle(), Rights::SetEvent).ok()
    }

    fn mark(&mut self, s: &Objects) -> Mark {
        let value = |at| s.page.load64(at);
        match s.page.load32(offset_of!(EnginePage, state)) {
            FAULTED => Mark::Faulted,
            INVALIDATED => Mark::NoDevice,
            _ => Mark::At(progress(value(offset_of!(EnginePage, counter)), value(offset_of!(EnginePage, lost_frames)))),
        }
    }

    fn invalidate(&mut self, s: &Objects) {
        s.page.store32(offset_of!(EnginePage, state), INVALIDATED);
        if let Some(e) = &s.event {
            e.set();
        }
    }
}

struct Connected {
    process: Handle,
    process_id: u32,
    user: User,
    windows_session: u32,
    weak: bool,
    boxed: bool,
    may_record: bool,
    /// only what its own Windows session plays
    may_record_own: bool,
    /// an AppContainer with the microphone capability; without it, its own session reaches it as silence
    microphone: bool,
    /// set when a session that the program may see is new, different or gone
    news: Option<Event>,
}

impl Program for Connected {
    fn user(&self) -> &[u8] {
        self.user.sid()
    }
    fn weak(&self) -> bool {
        self.weak
    }
    fn also(&mut self, other: Self) {
        self.weak |= other.weak;
        self.boxed |= other.boxed;
        let some = |may: bool, own: bool| may || own;
        let both = self.may_record && other.may_record;
        self.may_record_own = !both && some(self.may_record, self.may_record_own) && some(other.may_record, other.may_record_own);
        self.may_record = both;
        self.microphone &= other.microphone;
    }
    fn has_ended(&self) -> bool {
        self.process.is_signaled()
    }
}

enum Request {
    /// Without a number: the first device.
    Open { device: Option<DeviceNumber>, flow: Flow, format: Format, capacity: NonZeroU32 },
    Order { stream: NonZeroU64, order: Order },
    Volumes { stream: NonZeroU64, own: [Level; VOLUMES] },
    Event { stream: NonZeroU64, event: Event },
    Close { stream: NonZeroU64 },
    Take { device: DeviceNumber },
    GiveBack { device: DeviceNumber },
}

impl Request {
    /// The same once more, if it may have to wait for a device.
    fn again(&self) -> Option<Self> {
        match *self {
            Self::Open { device, flow, format, capacity } => Some(Self::Open { device, flow, format, capacity }),
            Self::Take { device } => Some(Self::Take { device }),
            _ => None,
        }
    }
}

/// Number of the stream and of the two handles in the program.
#[derive(Clone, Copy, Default)]
struct Opened {
    stream: u64,
    engine_section: u32,
    client_section: u32,
    period: u32,
}

/// Events that are being copied from programs. A program can make its call take as long as it likes, so there is a limit.
struct Copies {
    limits: Limits<REQUESTS>,
    last: u64,
}

struct Service {
    queue: Lock<Queue<(u64, Request), Result<Opened, Error>>>,
    programs: Lock<Programs<Connected>>,
    copies: Lock<Copies>,
    work: Event,
    /// a note was taken, see `ask_to_leave`
    room: Event,
    /// one for each place in the queue
    answered: [Option<Event>; REQUESTS],
    stopping: Lock<bool>,
    thread: Lock<Option<Thread>>,
    endpoints: Endpoints,
    /// Without them the meters show nothing, and everything else works.
    levels: Option<(Handle, Levels)>,
}

static SERVICE: Once<Service> = Once::new();

impl Service {
    /// Giving something up always gets through. If too many requests are waiting, the hub does it later, before anything else of
    /// this program.
    fn ask_to_leave(&self, program: u64, left: Left) -> Result<Opened, Error> {
        const PATIENCE: u32 = 20;
        for _ in 0..PATIENCE {
            let request = match left {
                Left::Stream(stream) => Request::Close { stream },
                Left::Device(device) => Request::GiveBack { device },
            };
            match self.ask(program, request) {
                Err(Error::Memory) => {}
                r => return r,
            }
            if self.programs.lock().note(program, left) {
                self.work.set();
                return Ok(Opened::default());
            }
            wait(&self.room, SLICE);
        }
        Err(Error::Memory)
    }

    fn leave(&self, hub: &mut Hub<System>, program: u64, left: Left) {
        let _ = match left {
            Left::Stream(stream) => close(hub, program, stream, milliseconds()),
            Left::Device(device) => hub.give_back(program, device),
        };
        self.room.set();
    }

    fn left_by(&self, program: u64) -> Option<Left> {
        self.programs.lock().left_by(program)
    }

    fn ask(&self, program: u64, request: Request) -> Result<Opened, Error> {
        let put = |_: &Connected, who: Who| self.queue.lock().put(who, (program, request));
        let place = self.programs.lock().with(program, put).ok_or(Error::Unknown)?.ok_or(Error::Memory)?;
        self.work.set();
        let answered = self.answered.get(place).and_then(Option::as_ref).ok_or(Error::Memory)?;
        loop {
            wait(answered, u32::MAX);
            // an old signal does no harm
            if let Some(r) = self.queue.lock().finish(place) {
                return r;
            }
        }
    }

    /// Copies an event of the program. Runs on the thread of the call: if the program makes it wait, only that call waits.
    fn copy_event(&self, program: u64, handle: u32) -> Result<Event, Error> {
        let begin = |c: &Connected, who: Who| {
            let mut copies = self.copies.lock();
            copies.last = copies.last.wrapping_add(1);
            let id = copies.last;
            copies.limits.take(id, who, Use::default()).map_err(|_| Error::Memory)?;
            Ok((id, c.process.duplicate()))
        };
        let (id, process) = self.programs.lock().with(program, begin).ok_or(Error::Unknown)??;
        let event = process.map_err(|_| Error::Memory).and_then(|p| take_event(&p, handle).map_err(|_| Error::BadRequest));
        self.copies.lock().limits.give_back(id);
        event
    }

    /// Works on the sessions as this program. They need no engine, so nobody waits for the hub.
    fn sessions<T>(&self, program: u64, f: impl FnOnce(&mut Sessions, &Asker) -> Result<T, sessions::Error>) -> Result<T, Error> {
        let run = |c: &Connected, who: Who| f(&mut SESSIONS.lock(), &Asker { who, windows_session: c.windows_session, others: c.may_record });
        self.programs.lock().with(program, run).ok_or(Error::Unknown)?.map_err(|e| match e {
            sessions::Error::Unknown => Error::Unknown,
            sessions::Error::Value => Error::BadRequest,
            sessions::Error::Full => Error::Memory,
        })
    }

    /// Tells programs about sessions that are new, different or gone. What it is they ask for themselves.
    fn tell(&self, ended: Option<News>) {
        let mut news = ended;
        loop {
            let Some(n) = news.or_else(|| SESSIONS.lock().news()) else { return };
            self.programs.lock().each(|c, who| {
                if n.is_for(&Asker { who, windows_session: c.windows_session, others: c.may_record }) {
                    c.news.iter().for_each(Event::set);
                }
            });
            news = None;
        }
    }

    fn open_session(&self, program: u64, wanted: &wire::OpenSession) -> Result<u64, Error> {
        let wanted = wanted.parse().map_err(|_| Error::BadRequest)?;
        let (process, process_id) = self.programs.lock().with(program, |c, _| (c.process.duplicate(), c.process_id)).ok_or(Error::Unknown)?;
        let process = process.map_err(|_| Error::Memory)?;
        let mut path = [0; 260];
        let n = program_path(&process, &mut path);
        let path = path.get(..n).and_then(Path::new).unwrap_or(Path::EMPTY);
        let group = new_guid().map_err(|_| Error::Memory)?;
        self.sessions(program, |all, a| all.open(a, &wanted, process_id, path, group))
    }

    /// The thread of the hub. It never closes a handle that a program has chosen, because that can wait without a limit.
    fn run(&'static self) {
        // so that it still notices an engine that uses up the processor
        set_priority(Priority::Highest);
        let mut hub = Hub::new(System(&self.endpoints, &self.levels));
        let mut part = 0usize;
        let mut next = milliseconds();
        loop {
            wait(&self.work, if hub.is_waiting() { SOON } else { SLICE });
            let stopping = *self.stopping.lock();
            loop {
                hub.advance(milliseconds());
                if hub.has_changed() || stopping {
                    self.queue.lock().again();
                }
                let Some((place, (program, request))) = self.take() else { break };
                let again = request.again();
                let r = if stopping { Err(Error::NotRunning) } else { self.carry_out(&mut hub, program, request) };
                match again.filter(|_| matches!(r, Err(Error::Later))) {
                    Some(request) => self.queue.lock().later(place, (program, request)),
                    None => self.queue.lock().answer(place, r),
                }
                if let Some(Some(e)) = self.answered.get(place) {
                    e.set();
                }
                self.tick(&mut hub, &mut next, &mut part);
            }
            self.tick(&mut hub, &mut next, &mut part);
            if stopping {
                hub.stop(milliseconds());
                return;
            }
        }
    }

    fn take(&self) -> Option<(usize, (u64, Request))> {
        self.queue.lock().take()
    }

    /// A slice, if it is time for one. After a pause of the whole computer there is one, not many.
    fn tick(&self, hub: &mut Hub<System>, next: &mut u64, part: &mut usize) {
        for _ in 0..GONE {
            let gone = self.programs.lock().next_gone();
            let Some(number) = gone else { break };
            hub.gone(number, milliseconds());
            let ended = SESSIONS.lock().end_of(number);
            let program = self.programs.lock().remove(number);
            drop(program);
            if ended.is_some() {
                self.tell(ended);
            }
        }
        for _ in 0..GONE {
            let left = self.programs.lock().next_left();
            let Some((number, left)) = left else { break };
            self.leave(hub, number, left);
        }
        self.tell(None);
        let now = milliseconds();
        if now < *next {
            return;
        }
        *next = now.saturating_add(u64::from(SLICE));
        hub.slice(now);
        if *part == 0 {
            SESSIONS.lock().look(|program, stream| hub.runs(program, stream));
        }
        let mut after = 0;
        loop {
            let next = SESSIONS.lock().waiting(after);
            let Some((program, stream)) = next else { break };
            after = stream;
            if let Some(stream) = NonZeroU64::new(stream) {
                // one that fails is sent again in the next slice
                let _ = send_volumes(hub, program, stream, now);
            }
        }
        self.programs.lock().look(*part, PARTS);
        *part = part.wrapping_add(1) % PARTS;
    }

    fn carry_out(&self, hub: &mut Hub<System>, program: u64, request: Request) -> Result<Opened, Error> {
        while let Some(left) = self.left_by(program) {
            self.leave(hub, program, left);
        }
        let now = milliseconds();
        // a copy, so that the table is not locked while the engine works
        let (user, weak, boxed, may_record, may_record_own, microphone, windows_session, process) = self
            .programs
            .lock()
            .with(program, |p, _| (p.user, p.weak, p.boxed, p.may_record, p.may_record_own, p.microphone, p.windows_session, p.process.duplicate()))
            .ok_or(Error::Unknown)?;
        match request {
            // It hears every program of the computer.
            Request::Open { flow: Flow::Capture, .. } if !may_record => Err(Error::NoRight),
            // An AppContainer hears only its own Windows session, as on Windows 11.
            Request::Open { flow: Flow::Loopback, .. } if !may_record && !may_record_own => Err(Error::NoRight),
            Request::Open { device, flow, format, capacity } => {
                let process = process.map_err(|_| Error::Memory)?;
                let device = device.or_else(|| self.endpoints.first()).ok_or(Error::NoDevice)?;
                let own_session = flow == Flow::Loopback && !may_record;
                // Windows 11 opens it with and without the capability; real sound without it is not measured, so it is silence
                let hears = Place { session: Some(windows_session), own_session, silent: own_session && !microphone };
                let (stream, period, objects) = hub.open_in(Who { process: program, user: user.sid(), weak }, hears, device, flow, format, capacity, now)?;
                let engine_section = give(&process, &objects.engine_section, View::Read);
                let client_section = give(&process, &objects.client_section, View::ReadWrite);
                let known = flow != Flow::Playback || SESSIONS.lock().add_stream(program, stream.get(), device.get()).is_ok();
                if let (Ok(e), Ok(c), true) = (engine_section, client_section, known) {
                    return Ok(Opened { stream: stream.get(), engine_section: e.get(), client_section: c.get(), period });
                }
                // If there is one handle, the program keeps it. Its number may stand for something else by now.
                let _ = close(hub, program, stream, now);
                Err(Error::Memory)
            }
            Request::Volumes { stream, own } => {
                // a recording has none
                if SESSIONS.lock().volumes(program, stream.get(), own).is_err() {
                    return hub.order(program, stream, Order::Look, now).map(|()| Opened::default());
                }
                send_volumes(hub, program, stream, now).map(|()| Opened::default())
            }
            Request::Order { stream, order } => {
                if order == Order::Start {
                    // it must not play louder than wanted
                    send_volumes(hub, program, stream, now)?;
                }
                let r = hub.order(program, stream, order, now);
                SESSIONS.lock().runs(program, stream.get(), hub.runs(program, stream.get()));
                r.map(|()| Opened::default())
            }
            Request::Event { stream, event } => {
                let objects = hub.stream_mut(program, stream)?;
                // the old event is still in the engine until the new one has arrived there, which holds its own handle
                objects.event = Some(event);
                hub.order(program, stream, Order::Event, now).map(|()| Opened::default())
            }
            Request::Close { stream } => close(hub, program, stream, now).map(|()| Opened::default()),
            // On Windows programs with low integrity may do this too. What it does for an AppContainer is not measured yet.
            Request::Take { .. } if boxed => Err(Error::NotAllowed),
            Request::Take { device } => hub.take(Who { process: program, user: user.sid(), weak }, device, now).map(|()| Opened::default()),
            Request::GiveBack { device } => hub.give_back(program, device).map(|()| Opened::default()),
        }
    }
}

fn close(hub: &mut Hub<System>, program: u64, stream: NonZeroU64, now: u64) -> Result<(), Error> {
    SESSIONS.lock().remove_stream(program, stream.get());
    hub.close(program, stream, now)
}

/// Sends the volumes of the stream if the engine does not have them yet.
fn send_volumes(hub: &mut Hub<System>, program: u64, stream: NonZeroU64, now: u64) -> Result<(), Error> {
    // the lock is not held while the engine works
    let volumes = SESSIONS.lock().to_send(program, stream.get());
    let Some(volumes) = volumes else { return Ok(()) };
    let r = hub.order(program, stream, Order::Volumes(volumes), now);
    // for one that is gone there is nothing to send again
    if r.is_err() && !matches!(r, Err(Error::Unknown | Error::Invalidated)) {
        SESSIONS.lock().not_sent(program, stream.get());
    }
    r
}

/// The codes that programs get from the audio functions of Windows.
fn code(e: Error) -> i32 {
    let c: u32 = match e {
        Error::Streams | Error::NoDevice | Error::Later => 0x8889_000F, // AUDCLNT_E_ENDPOINT_CREATE_FAILED
        Error::Taken => 0x8889_000A,       // AUDCLNT_E_DEVICE_IN_USE
        Error::Memory => 0x8007_000E,      // E_OUTOFMEMORY
        Error::NotRunning => 0x8889_0010,  // AUDCLNT_E_SERVICE_NOT_RUNNING
        Error::Invalidated => 0x8889_0004, // AUDCLNT_E_DEVICE_INVALIDATED
        Error::Unsupported => 0x8889_0008, // AUDCLNT_E_UNSUPPORTED_FORMAT
        Error::WrongState => 0x8889_0005,  // AUDCLNT_E_NOT_STOPPED
        Error::NotAllowed => 0x8889_000E,  // AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED
        Error::NoRight => 0x8007_0005,     // E_ACCESSDENIED
        Error::Unknown => 0x8007_0006,     // E_HANDLE
        Error::BadRequest => 0x8007_0057,  // E_INVALIDARG
    };
    c as i32
}

fn result(r: Result<Opened, Error>) -> i32 {
    r.map_or_else(code, |_| 0)
}

/// `AUDIO_OPEN` in orosiaudio.idl.
#[repr(C)]
pub struct OpenRequest {
    capacity: u32,
    endpoint: u32,
    format: [u8; MAX_BYTES],
    flow: u32,
}

const _: () = assert!(size_of::<OpenRequest>() == 52);

/// `AUDIO_NAME` in orosiaudio.idl.
#[repr(C)]
pub struct NameRequest {
    pin: u32,
    twin: u32,
    name: [u16; LONGEST],
}

/// `AUDIO_OPENED` in orosiaudio.idl.
#[repr(C)]
#[derive(Default)]
pub struct OpenReply {
    stream: u64,
    engine_section: u32,
    client_section: u32,
    period: u32,
    reserved: u32,
}

/// The number of a program travels as the value of the context handle.
type Context = *mut core::ffi::c_void;

fn start() -> Result<(), u32> {
    let work = Event::new().map_err(|e| e.0)?;
    let room = Event::new().map_err(|e| e.0)?;
    let answered = Event::several().map_err(|e| e.0)?;
    let service = Service {
        queue: Lock::new(Queue::new()),
        programs: Lock::new(Programs::new()),
        copies: Lock::new(Copies { limits: Limits::new(&REQUEST_SHARES), last: 0 }),
        work,
        room,
        answered,
        stopping: Lock::new(false),
        thread: Lock::new(None),
        endpoints: Endpoints::new().map_err(|e| e.0)?,
        levels: Levels::new().ok(),
    };
    SESSIONS.lock().begin_after(milliseconds().wrapping_shl(20));
    let service = SERVICE.set(service).map_err(|_| 1056u32)?;
    let thread = Thread::start(|| {
        if let Some(s) = SERVICE.get() {
            s.run();
        }
    })
    .map_err(|e| e.0)?;
    *service.thread.lock() = Some(thread);
    // it is never waited for, because a driver may hold it
    Thread::start(|| {
        if let Some(s) = SERVICE.get() {
            s.endpoints.run(&s.work);
        }
    })
    .map_err(|e| e.0)?;
    Ok(())
}

#[allow(unsafe_code)]
mod exports {
    use super::*;

    extern "C" {
        static OrosiAudio_v1_0_s_ifspec: Context;
    }

    fn interface() -> Interface {
        // SAFETY: made by widl, never written.
        unsafe { Interface::new(OrosiAudio_v1_0_s_ifspec) }
    }

    /// Called once by audiosrv.exe before it reports that it runs. Returns an error code of the system, or 0.
    #[no_mangle]
    pub extern "C" fn OrosiAudioStart() -> u32 {
        start().and_then(|()| serve(interface(), ENDPOINT, ENDPOINT_ACCESS, &CONNECTIONS).map_err(|e| e.0)).err().unwrap_or(0)
    }

    #[no_mangle]
    pub extern "system" fn MIDL_user_allocate(bytes: usize) -> Context {
        allocate(bytes)
    }

    /// # Safety
    /// Called by the generated file with memory from `MIDL_user_allocate`.
    #[no_mangle]
    pub unsafe extern "system" fn MIDL_user_free(p: Context) {
        // SAFETY: as promised by the caller.
        unsafe { free(p) }
    }

    /// Ends the engine. Waiting requests get an error. A call that a program holds up does not hold up the service.
    #[no_mangle]
    pub extern "C" fn OrosiAudioStop() {
        let Some(s) = SERVICE.get() else { return };
        s.queue.lock().close();
        *s.stopping.lock() = true;
        s.endpoints.stop();
        s.work.set();
        let thread = s.thread.lock().take();
        if let Some(t) = thread {
            t.wait(3000);
        }
        stop_listening();
        if let Ok(t) = Thread::start(|| end(interface())) {
            t.wait(1000);
        }
    }

    /// # Safety
    /// Called by the RPC runtime: `binding` belongs to this call and `program` is a place for the result.
    #[no_mangle]
    pub unsafe extern "C" fn AudioConnect(binding: Context, version: u32, program: *mut Context) -> i32 {
        const VERSION: u32 = 1;
        let Some(s) = SERVICE.get().filter(|_| version == VERSION) else { return code(Error::NotRunning) };
        // SAFETY: as promised by the caller.
        let c = match Caller::of(unsafe { Binding::new(binding) }) {
            Ok(c) => c,
            Err(e) => return (0x8007_0000 | (e.0 & 0xFFFF)) as i32, // HRESULT_FROM_WIN32
        };
        let number = s.programs.lock().connect(c.process_id, Connected { process: c.process, process_id: c.process_id, user: c.user, windows_session: c.session, weak: c.weak, boxed: c.boxed, may_record: c.may_record, may_record_own: c.may_record_own, microphone: c.microphone, news: None });
        match number.and_then(|n| usize::try_from(n).ok()) {
            Some(n) => {
                // SAFETY: as promised by the caller.
                unsafe { program.write(n as Context) };
                0
            }
            None => code(Error::Memory),
        }
    }

    /// The number of a playback device that the program knows by its name.
    ///
    /// # Safety
    /// Called by the RPC runtime, which has checked the context and made both structures.
    #[no_mangle]
    pub unsafe extern "C" fn AudioFind(program: Context, name: *const NameRequest, endpoint: *mut u32) -> i32 {
        // SAFETY: as promised by the caller. It is not written while the call lasts.
        let q = unsafe { &*name };
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        if s.programs.lock().with(program as usize as u64, |_, _| ()).is_none() {
            return code(Error::Unknown);
        }
        // a name without its zero may have been cut off
        let Some(name) = Name::new(&q.name, q.pin, q.twin).filter(|_| q.name.contains(&0)) else { return code(Error::BadRequest) };
        let Some(number) = s.endpoints.find(&name) else { return code(Error::NoDevice) };
        // SAFETY: as promised by the caller.
        unsafe { endpoint.write(number.get()) };
        0
    }

    /// # Safety
    /// Called by the RPC runtime, which has checked the context and made both structures.
    #[no_mangle]
    pub unsafe extern "C" fn AudioOpen(program: Context, request: *const OpenRequest, reply: *mut OpenReply) -> i32 {
        // SAFETY: as promised by the caller.
        let q = unsafe { request.read() };
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        let Ok(format) = Format::parse(&q.format) else { return code(Error::Unsupported) };
        let Some(capacity) = NonZeroU32::new(q.capacity) else { return code(Error::BadRequest) };
        let flow = match q.flow { 0 => Flow::Playback, 1 => Flow::Loopback, _ => return code(Error::BadRequest) };
        match s.ask(program as usize as u64, Request::Open { device: NonZeroU32::new(q.endpoint), flow, format, capacity }) {
            Ok(o) => {
                let r = OpenReply { stream: o.stream, engine_section: o.engine_section, client_section: o.client_section, period: o.period, reserved: 0 };
                // SAFETY: as promised by the caller.
                unsafe { reply.write(r) };
                0
            }
            Err(e) => code(e),
        }
    }

    /// Start, stop, reset, look and event (`value` is the number of a handle).
    #[no_mangle]
    pub extern "C" fn AudioOrder(program: Context, stream: u64, order: u32, value: u32) -> i32 {
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        let Some(stream) = NonZeroU64::new(stream) else { return code(Error::Unknown) };
        let request = match order {
            1 => Request::Order { stream, order: Order::Start },
            2 => Request::Order { stream, order: Order::Stop },
            3 => Request::Order { stream, order: Order::Reset },
            4 => Request::Order { stream, order: Order::Look },
            5 => match s.copy_event(program as usize as u64, value) {
                Ok(event) => Request::Event { stream, event },
                Err(e) => return code(e),
            },
            _ => return code(Error::BadRequest),
        };
        result(s.ask(program as usize as u64, request))
    }

    /// # Safety
    /// Called by the RPC runtime with eight 32-bit floats.
    #[no_mangle]
    pub unsafe extern "C" fn AudioVolumes(program: Context, stream: u64, volumes: *const [u32; VOLUMES]) -> i32 {
        // SAFETY: as promised by the caller.
        let volumes = unsafe { volumes.read() }.map(f32::from_bits);
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        let Some(stream) = NonZeroU64::new(stream) else { return code(Error::Unknown) };
        let mut own = [Level::FULL; VOLUMES];
        for (to, v) in own.iter_mut().zip(volumes) {
            let Some(l) = Level::new(v) else { return code(Error::BadRequest) };
            *to = l;
        }
        result(s.ask(program as usize as u64, Request::Volumes { stream, own }))
    }

    #[no_mangle]
    pub extern "C" fn AudioClose(program: Context, stream: u64) -> i32 {
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        let Some(stream) = NonZeroU64::new(stream) else { return code(Error::Unknown) };
        result(s.ask_to_leave(program as usize as u64, Left::Stream(stream)))
    }

    /// Puts a stream into a session, whose volume it then has too.
    #[no_mangle]
    pub extern "C" fn AudioJoin(program: Context, stream: u64, session: u64) -> i32 {
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        let p = program as usize as u64;
        let r = s.sessions(p, |all, _| all.join(p, stream, session));
        s.tell(None);
        r.map_or_else(code, |()| 0)
    }

    /// Returns the number of the program's own session, a new one if there is none.
    ///
    /// # Safety
    /// Called by the RPC runtime, which has checked the context and made both.
    #[no_mangle]
    pub unsafe extern "C" fn AudioSessionOpen(program: Context, request: *const wire::OpenSession, session: *mut u64) -> i32 {
        // SAFETY: as promised by the caller. It is not written while the call lasts.
        let q = unsafe { &*request };
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        match s.open_session(program as usize as u64, q) {
            Ok(n) => {
                s.tell(None);
                // SAFETY: as promised by the caller.
                unsafe { session.write(n) };
                0
            }
            Err(e) => code(e),
        }
    }

    /// Sessions on this device whose numbers come after `after`. Less than the most: that was all.
    ///
    /// # Safety
    /// Called by the RPC runtime, which has checked the context and made the rest.
    #[no_mangle]
    pub unsafe extern "C" fn AudioSessionList(program: Context, device: *const [u16; 64], after: u64, numbers: *mut [u64; wire::NUMBERS], count: *mut u32) -> i32 {
        // SAFETY: as promised by the caller. It is not written while the call lasts.
        let device = unsafe { &*device };
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        let p = program as usize as u64;
        // measured for an AppContainer
        if s.programs.lock().with(p, |c, _| c.boxed) == Some(true) {
            return code(Error::NoRight);
        }
        let Some(device) = sessions::Device::new(device).filter(|_| device.contains(&0)) else { return code(Error::BadRequest) };
        let mut found = [0; wire::NUMBERS];
        match s.sessions(p, |all, a| Ok(all.list(a, &device, after, &mut found))) {
            Ok(n) => {
                // SAFETY: as promised by the caller.
                unsafe {
                    numbers.write(found);
                    count.write(n as u32);
                }
                0
            }
            Err(e) => code(e),
        }
    }

    /// # Safety
    /// Called by the RPC runtime, which has checked the context and made the place for the result.
    #[no_mangle]
    pub unsafe extern "C" fn AudioSessionRead(program: Context, session: u64, reply: *mut wire::SessionReply) -> i32 {
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        let p = program as usize as u64;
        match s.sessions(p, |all, a| all.read(a, session).map(|s| (wire::SessionReply::from(s), s.owner()))) {
            Ok((mut r, owner)) => {
                let programs = s.programs.lock();
                let user = |n| programs.with(n, |c, _| c.user);
                r.same_user = u32::from(user(p).is_some() && user(p) == user(owner));
                drop(programs);
                // SAFETY: as promised by the caller.
                unsafe { reply.write(r) };
                0
            }
            Err(e) => code(e),
        }
    }

    /// The peaks of a session before its volumes, or if there is no number, of everything that a device plays.
    ///
    /// # Safety
    /// Called by the RPC runtime, which has checked the context and made the rest.
    #[no_mangle]
    pub unsafe extern "C" fn AudioLevels(program: Context, session: u64, device: *const [u16; 64], channels: *mut u32, peaks: *mut [u32; sessions::CHANNELS]) -> i32 {
        // SAFETY: as promised by the caller. It is not written while the call lasts.
        let device = unsafe { &*device };
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        let p = program as usize as u64;
        let table = s.levels.as_ref().map(|l| &l.1);
        let r = if session != 0 {
            s.sessions(p, |all, a| all.levels(a, session, |n| table?.stream(n).map(|p| p.values)))
        } else if let Some(device) = sessions::Device::new(device).filter(|_| device.contains(&0)) {
            // it says how loud every program of the computer is, so the rule is that for a recording of it
            match s.programs.lock().with(p, |c, _| c.may_record) {
                Some(true) => {
                    let stream = SESSIONS.lock().plays_on(&device);
                    let p = stream.and_then(|n| table?.device_of(n)).unwrap_or_default();
                    Ok((p.channels as usize, p.values))
                }
                Some(false) => Err(Error::NoRight),
                None => Err(Error::Unknown),
            }
        } else {
            Err(Error::BadRequest)
        };
        match r {
            Ok((n, values)) => {
                // SAFETY: as promised by the caller.
                unsafe {
                    channels.write(n as u32);
                    peaks.write(values.map(f32::to_bits));
                }
                0
            }
            Err(e) => code(e),
        }
    }

    /// # Safety
    /// As for `AudioSessionRead`.
    #[no_mangle]
    pub unsafe extern "C" fn AudioSessionText(program: Context, session: u64, kind: u32, text: *mut [u16; wire::LONGEST]) -> i32 {
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        match s.sessions(program as usize as u64, |all, a| all.read(a, session).and_then(|s| wire::read_text(s, kind))) {
            Ok(t) => {
                // SAFETY: as promised by the caller.
                unsafe { text.write(t) };
                0
            }
            Err(e) => code(e),
        }
    }

    fn change_session(program: Context, session: u64, change: Result<sessions::Change, sessions::Error>, context: sessions::Guid) -> i32 {
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        let r = s.sessions(program as usize as u64, |all, a| all.change(a, session, &change?, context));
        s.tell(None);
        r.map_or_else(code, |_| 0)
    }

    /// From now on the event is set when there is something new about sessions that the program may see. It replaces the one before.
    #[no_mangle]
    pub extern "C" fn AudioSessionNotices(program: Context, event: u32) -> i32 {
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        let p = program as usize as u64;
        let event = match s.copy_event(p, event) {
            Ok(e) => e,
            Err(e) => return code(e),
        };
        // the old one is closed when the lock is free again
        let old = s.programs.lock().with_mut(p, |c| c.news.replace(event));
        old.map_or(code(Error::Unknown), |_| 0)
    }

    /// # Safety
    /// Called by the RPC runtime with eight numbers and a GUID.
    #[no_mangle]
    pub unsafe extern "C" fn AudioSessionChange(program: Context, session: u64, kind: u32, index: u32, values: *const [u32; sessions::CHANNELS], context: *const sessions::Guid) -> i32 {
        // SAFETY: as promised by the caller.
        let (values, context) = unsafe { (values.read(), context.read()) };
        change_session(program, session, wire::change(kind, index, &values), context)
    }

    /// # Safety
    /// Called by the RPC runtime with a text of that length and a GUID.
    #[no_mangle]
    pub unsafe extern "C" fn AudioSessionSetText(program: Context, session: u64, kind: u32, text: *const [u16; wire::LONGEST], context: *const sessions::Guid) -> i32 {
        // SAFETY: as promised by the caller.
        let (text, context) = unsafe { (text.read(), context.read()) };
        change_session(program, session, wire::text_change(kind, &text), context)
    }

    /// Before the program opens the device itself, to play alone.
    #[no_mangle]
    pub extern "C" fn AudioTake(program: Context, endpoint: u32) -> i32 {
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        let Some(device) = NonZeroU32::new(endpoint) else { return code(Error::BadRequest) };
        result(s.ask(program as usize as u64, Request::Take { device }))
    }

    #[no_mangle]
    pub extern "C" fn AudioGiveBack(program: Context, endpoint: u32) -> i32 {
        let Some(s) = SERVICE.get() else { return code(Error::NotRunning) };
        let Some(device) = NonZeroU32::new(endpoint) else { return code(Error::BadRequest) };
        result(s.ask_to_leave(program as usize as u64, Left::Device(device)))
    }

    /// # Safety
    /// Called by the RPC runtime, which has checked the context.
    #[no_mangle]
    pub unsafe extern "C" fn AudioDisconnect(program: *mut Context) -> i32 {
        // SAFETY: as promised by the caller. A context of 0 tells the runtime that it is gone.
        let p = unsafe { program.replace(core::ptr::null_mut()) };
        AUDIO_PROGRAM_rundown(p);
        0
    }

    /// The connection is gone.
    #[no_mangle]
    pub extern "system" fn AUDIO_PROGRAM_rundown(program: Context) {
        if let Some(s) = SERVICE.get() {
            s.programs.lock().disconnect(program as usize as u64);
            s.work.set();
        }
    }

    /// The generated file wants one for each type of handle. No handle is ever made with this type.
    #[no_mangle]
    pub extern "system" fn AUDIO_PROGRAM_WAITING_rundown(_: Context) {}
}
