#pragma once
#include <windows.h>
#include <xaudio2.h>
#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>
namespace orosi {
enum class Cue {
  Pickup,
  Place,
  Deal,
  Flip,
  Invalid,
  Foundation,
  Undo,
  Hint,
  Victory,
  Achievement,
  Interface,
  Count
};
class Audio {
  struct Clip {
    std::vector<BYTE> data;
    IXAudio2SourceVoice *voice{};
  };
  std::array<Cue, 32> queue{};
  std::atomic<unsigned> head{}, tail{};
  std::atomic<int> volume{70};
  std::atomic<bool> quit{};
  HANDLE wake{};
  std::thread worker;
  static bool load(const std::filesystem::path &p, Clip &clip,
                   WAVEFORMATEX &fmt) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    auto size = in.tellg();
    if (size < 44 || size > 2097152)
      return false;
    std::vector<BYTE> b(static_cast<size_t>(size));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char *>(b.data()), size))
      return false;
    if (memcmp(b.data(), "RIFF", 4) || memcmp(b.data() + 8, "WAVE", 4))
      return false;
    for (size_t i = 12; i + 8 <= b.size();) {
      DWORD n;
      memcpy(&n, b.data() + i + 4, 4);
      if (n > b.size() - i - 8)
        return false;
      if (!memcmp(b.data() + i, "fmt ", 4) && n >= 16)
        memcpy(&fmt, b.data() + i + 8, 16);
      if (!memcmp(b.data() + i, "data", 4))
        clip.data.assign(b.begin() + i + 8, b.begin() + i + 8 + n);
      i += 8 + n + (n & 1);
    }
    return fmt.wFormatTag == WAVE_FORMAT_PCM && fmt.wBitsPerSample == 16 &&
           fmt.nChannels >= 1 && fmt.nChannels <= 2 &&
           fmt.nSamplesPerSec >= 8000 && fmt.nSamplesPerSec <= 96000 &&
           fmt.nBlockAlign == 2 * fmt.nChannels && !clip.data.empty() &&
           clip.data.size() % fmt.nBlockAlign == 0;
  }
  void run(std::filesystem::path dir, IXAudio2VoiceCallback *observer) {
    HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IXAudio2 *device{};
    IXAudio2MasteringVoice *master{};
    std::array<Clip, int(Cue::Count)> clips{};
    const wchar_t *ids[] = {L"pickup",      L"placement", L"dealing",
                            L"flipping",    L"invalid",   L"foundation",
                            L"undo",        L"hint",      L"victory",
                            L"achievement", L"interface"};
    if (SUCCEEDED(com) && SUCCEEDED(XAudio2Create(&device, 0, XAUDIO2_DEFAULT_PROCESSOR)) &&
        SUCCEEDED(device->CreateMasteringVoice(&master))) {
      for (int i = 0; i < int(Cue::Count); ++i) {
        WAVEFORMATEX fmt{};
        if (load(dir / (std::wstring(ids[i]) + L".wav"), clips[i], fmt))
          device->CreateSourceVoice(&clips[i].voice, &fmt, 0, XAUDIO2_DEFAULT_FREQ_RATIO, observer);
      }
      while (!quit) {
        WaitForSingleObject(wake, INFINITE);
        master->SetVolume(volume.load() / 100.f);
        while (!quit && tail.load() != head.load()) {
          Cue e = queue[tail.load() % queue.size()];
          ++tail;
          auto &c = clips[int(e)];
          if (c.voice && volume) {
            XAUDIO2_VOICE_STATE state{};
            c.voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            if (state.BuffersQueued)
              continue;
            XAUDIO2_BUFFER b{};
            b.AudioBytes = static_cast<UINT32>(c.data.size());
            b.pAudioData = c.data.data();
            b.Flags = XAUDIO2_END_OF_STREAM;
            if (SUCCEEDED(c.voice->SubmitSourceBuffer(&b)))
              c.voice->Start();
          }
        }
      }
    }
    for (auto &c : clips)
      if (c.voice)
        c.voice->DestroyVoice();
    if (master)
      master->DestroyVoice();
    if (device)
      device->Release();
    if (SUCCEEDED(com))
      CoUninitialize();
  }

public:
  void start(std::filesystem::path p, IXAudio2VoiceCallback *observer = nullptr) {
    wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (wake)
      worker = std::thread([this, p, observer] { run(p, observer); });
  }
  void gain(int v) {
    volume = v;
    if (wake)
      SetEvent(wake);
  }
  void play(Cue e) {
    unsigned h = head.load();
    if (!wake || !volume || h - tail.load() >= queue.size())
      return;
    queue[h % queue.size()] = e;
    head = h + 1;
    SetEvent(wake);
  }
  ~Audio() {
    if (worker.joinable()) {
      quit = true;
      SetEvent(wake);
      worker.join();
    }
    if (wake)
      CloseHandle(wake);
  }
};
} // namespace orosi
