#include "../app/audio.hpp"
#include <iostream>

struct Completion final : IXAudio2VoiceCallback {
  HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  std::atomic<HRESULT> error{S_OK};
  ~Completion() { if (event) CloseHandle(event); }
  void STDMETHODCALLTYPE OnBufferEnd(void *) override { SetEvent(event); }
  void STDMETHODCALLTYPE OnVoiceError(void *, HRESULT hr) override {
    error = hr;
    SetEvent(event);
  }
  void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
  void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
  void STDMETHODCALLTYPE OnStreamEnd() override {}
  void STDMETHODCALLTYPE OnBufferStart(void *) override {}
  void STDMETHODCALLTYPE OnLoopEnd(void *) override {}
};

int wmain(int argc, wchar_t **argv) {
  if (argc != 2 || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
  IXAudio2 *device = nullptr;
  IXAudio2MasteringVoice *master = nullptr;
  HRESULT hr = XAudio2Create(&device);
  if (SUCCEEDED(hr)) hr = device->CreateMasteringVoice(&master);
  if (master) master->DestroyVoice();
  if (device) device->Release();
  CoUninitialize();
  if (hr == XAUDIO2_E_DEVICE_INVALIDATED || hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) {
    std::cerr << "No audio endpoint available.\n";
    return 77;
  }
  if (FAILED(hr)) { std::cerr << "XAudio2 error " << std::hex << hr; return 1; }

  Completion callback;
  if (!callback.event) return 1;
  orosi::Audio audio;
  audio.start(argv[1], &callback);
  audio.gain(12);
  for (int n = 0; n < int(orosi::Cue::Count); ++n) {
    audio.play(static_cast<orosi::Cue>(n));
    if (WaitForSingleObject(callback.event, 15000) != WAIT_OBJECT_0 || FAILED(callback.error.load())) {
      std::cerr << "Playback failed for event " << n << '\n'; return 1;
    }
  }
  std::cout << "XAudio2 completed all eleven event buffers.\n";
  return 0;
}
