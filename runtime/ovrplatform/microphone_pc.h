// The stand-in's microphone (PC): real WASAPI capture behind ovr_Microphone_*. Included by ovrplatform_standin.c.
//
// What the game does with it (EchoDecomp specs/net-protocol/voice.md): "Using OVR provider for mic input" makes pnsovr
// the source of samples only. Once per update CR15NetVoipBroadcasterCS::UpdateEncode calls pnsovr's MicRead, which is
// ovr_Microphone_GetPCM(mic, out, 2400): 16-bit mono at 48 kHz, any count. The game cuts that into 960-sample frames,
// keeps the rest for the next update, and encodes with pnsrad's own Opus, so the ovr_Voip_* calls are not needed.
//
// Start / Stop / GetPCM run on the game's threads and never wait for the audio system: opening a device can take
// seconds, so a capture thread does all of it. Each Start makes a new Capture; Stop only tells that one to end.
//
// Device: the microphone the VR runtime has selected (LibOVR's ovr_GetAudioDeviceInGuidStr, an endpoint id), else the
// Windows default recording device. A device that goes away is reopened. Nothing is captured before the game's Start
// or after its Stop, and no sound is ever written to disk: the log gets levels only.
#ifndef EVR_MICROPHONE_PC_H
#define EVR_MICROPHONE_PC_H

#define COBJMACROS
#include <initguid.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <math.h>

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

DEFINE_GUID(kClsidDeviceEnumerator, 0xBCDE0395, 0xE52F, 0x467C, 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E);
DEFINE_GUID(kIidDeviceEnumerator, 0xA95664D2, 0x9614, 0x4F35, 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6);
DEFINE_GUID(kIidAudioClient, 0x1CB9AD4C, 0xDBFA, 0x4C32, 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2);
DEFINE_GUID(kIidCaptureClient, 0xC8ADBD64, 0xE71E, 0x48A0, 0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17);

#define MIC_RATE 48000
#define MIC_RING (MIC_RATE / 4)     // 250 ms: a slow reader gets recent sound, not sound a second old
#define MIC_FRESH (MIC_RATE / 50)   // 20 ms: what is kept when the game starts reading again
#define MIC_IDLE_MS 200             // no read for this long: the game was not recording (push to talk, a loading screen)

typedef struct Capture Capture;
typedef struct {
  volatile LONG refs;   // the game's handle, and one for each capture thread
  CRITICAL_SECTION lock;
  Capture* current;     // the capture that may fill the ring; NULL when stopped
  int16_t ring[MIC_RING];
  size_t head, count;
  ULONGLONG lastRead;
  uint64_t read;        // samples the game took, since the last level line
} Mic;
struct Capture {
  Mic* mic;
  HANDLE stop;          // set by Stop. Both sides hold the capture: refs
  volatile LONG refs;
};

static void MicRelease(Mic* m) {
  if (InterlockedDecrement(&m->refs) != 0) return;
  DeleteCriticalSection(&m->lock);
  free(m);
}
static void CaptureRelease(Capture* c) {
  if (InterlockedDecrement(&c->refs) != 0) return;
  CloseHandle(c->stop);
  free(c);
}

// in == NULL: silence. Returns nothing to the ring once this capture was stopped.
static void MicPush(Capture* c, const int16_t* in, size_t n) {
  Mic* m = c->mic;
  EnterCriticalSection(&m->lock);
  if (m->current == c) {
    for (size_t i = 0; i < n; ++i) {
      m->ring[(m->head + m->count) % MIC_RING] = in ? in[i] : 0;
      if (m->count < MIC_RING) m->count++;
      else m->head = (m->head + 1) % MIC_RING;  // full: the oldest sample goes
    }
  }
  LeaveCriticalSection(&m->lock);
}

// The microphone chosen in the VR runtime. LibOVR is already loaded and initialised by the game in VR; without it
// (-noovr) there is no choice to respect.
static bool VrMicId(WCHAR* id /* 128 */) {
  typedef int (*GetIdFn)(WCHAR*);
  HMODULE ovr = GetModuleHandleW(L"LibOVRRT64_1.dll");
  GetIdFn get = ovr ? (GetIdFn)(void*)GetProcAddress(ovr, "ovr_GetAudioDeviceInGuidStr") : NULL;
  id[0] = 0;
  if (!get || get(id) < 0) return false;
  id[127] = 0;
  return id[0] != 0;
}

// Opens dev as 48 kHz mono 16-bit; Windows converts from whatever the device runs at.
static HRESULT OpenClient(IMMDevice* dev, HANDLE ready, IAudioClient** client, IAudioCaptureClient** capture) {
  WAVEFORMATEX f = {WAVE_FORMAT_PCM, 1, MIC_RATE, MIC_RATE * 2, 2, 16, 0};
  HRESULT hr = IMMDevice_Activate(dev, &kIidAudioClient, CLSCTX_ALL, NULL, (void**)client);
  if (SUCCEEDED(hr))
    hr = IAudioClient_Initialize(*client, AUDCLNT_SHAREMODE_SHARED,
                                 AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                     AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                 1000000 /* 100 ms */, 0, &f, NULL);
  if (SUCCEEDED(hr)) hr = IAudioClient_SetEventHandle(*client, ready);
  if (SUCCEEDED(hr)) hr = IAudioClient_GetService(*client, &kIidCaptureClient, (void**)capture);
  if (SUCCEEDED(hr)) hr = IAudioClient_Start(*client);
  if (FAILED(hr)) {
    if (*capture) IAudioCaptureClient_Release(*capture);
    if (*client) IAudioClient_Release(*client);
    *capture = NULL;
    *client = NULL;
  }
  return hr;
}

static double Dbfs(int peak) { return 20.0 * log10((peak > 0 ? peak : 1) / 32768.0); }

// One device from open to its end. Returns S_OK when stopped, else why the device ended or did not open.
static HRESULT CaptureDevice(Capture* c, IMMDeviceEnumerator* devices, HANDLE ready) {
  IMMDevice* dev = NULL;
  IAudioClient* client = NULL;
  IAudioCaptureClient* capture = NULL;
  WCHAR id[128];
  const char* which = "the VR runtime's microphone";
  HRESULT hr = E_FAIL;
  if (VrMicId(id)) {
    hr = IMMDeviceEnumerator_GetDevice(devices, id, &dev);
    if (SUCCEEDED(hr)) hr = OpenClient(dev, ready, &client, &capture);
    if (FAILED(hr)) Log("microphone: %s did not open (0x%08lx); trying the Windows default", which, (unsigned long)hr);
  }
  if (FAILED(hr)) {
    if (dev) IMMDevice_Release(dev);
    dev = NULL;
    which = "the Windows default recording device";
    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, eCapture, eConsole, &dev);
    if (SUCCEEDED(hr)) hr = OpenClient(dev, ready, &client, &capture);
  }
  if (FAILED(hr)) {
    if (dev) IMMDevice_Release(dev);
    return hr;
  }
  LPWSTR opened = NULL;
  if (SUCCEEDED(IMMDevice_GetId(dev, &opened))) {
    Log("microphone started: %s, %ls", which, opened);
    CoTaskMemFree(opened);
  }

  // A level line after 2 s, then every 30 s.
  int peak = 0;
  uint64_t captured = 0, lineAt = 2 * MIC_RATE;
  HANDLE waits[2] = {c->stop, ready};
  bool stopped = false;
  while (SUCCEEDED(hr)) {
    // The timeout also notices a device that vanished without a last event: GetNextPacketSize then fails.
    if (WaitForMultipleObjects(2, waits, FALSE, 500) == WAIT_OBJECT_0) { stopped = true; break; }
    UINT32 packet = 0;
    while (SUCCEEDED(hr = IAudioCaptureClient_GetNextPacketSize(capture, &packet)) && packet != 0) {
      BYTE* data = NULL;
      UINT32 frames = 0;
      DWORD flags = 0;
      hr = IAudioCaptureClient_GetBuffer(capture, &data, &frames, &flags, NULL, NULL);
      if (FAILED(hr)) break;
      const int16_t* in = (flags & AUDCLNT_BUFFERFLAGS_SILENT) ? NULL : (const int16_t*)data;
      for (UINT32 i = 0; in && i < frames; ++i) {
        int v = in[i] < 0 ? -in[i] : in[i];
        if (v > peak) peak = v;
      }
      MicPush(c, in, frames);
      captured += frames;
      IAudioCaptureClient_ReleaseBuffer(capture, frames);
    }
    if (captured >= lineAt) {
      EnterCriticalSection(&c->mic->lock);
      uint64_t read = c->mic->read;
      c->mic->read = 0;
      LeaveCriticalSection(&c->mic->lock);
      Log("microphone level: peak %.1f dBFS%s; %llu samples captured in all, the game read %llu since the last line",
          Dbfs(peak), peak ? "" : " (silence: muted?)", (unsigned long long)captured, (unsigned long long)read);
      lineAt = captured + 30 * MIC_RATE;
      peak = 0;
    }
  }
  IAudioClient_Stop(client);
  IAudioCaptureClient_Release(capture);
  IAudioClient_Release(client);
  IMMDevice_Release(dev);
  Log("microphone stopped after %llu samples", (unsigned long long)captured);
  return stopped ? S_OK : hr;
}

static DWORD WINAPI CaptureThread(LPVOID arg) {
  Capture* c = arg;
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
  IMMDeviceEnumerator* devices = NULL;
  HANDLE ready = CreateEventW(NULL, FALSE, FALSE, NULL);
  HRESULT hr = CoCreateInstance(&kClsidDeviceEnumerator, NULL, CLSCTX_ALL, &kIidDeviceEnumerator, (void**)&devices);
  if (FAILED(hr) || !ready) {
    Log("microphone: Windows audio is not available (0x%08lx)", (unsigned long)hr);
  } else {
    HRESULT said = S_OK;
    while (WaitForSingleObject(c->stop, 0) != WAIT_OBJECT_0) {
      hr = CaptureDevice(c, devices, ready);
      if (hr == S_OK) break;
      if (hr != said)  // once for each new reason, not every second
        Log("microphone: no sound (0x%08lx%s); trying again every second", (unsigned long)hr,
            hr == E_ACCESSDENIED ? ", Windows' microphone privacy setting refuses it" : "");
      said = hr;
      if (WaitForSingleObject(c->stop, 1000) == WAIT_OBJECT_0) break;
    }
  }
  if (devices) IMMDeviceEnumerator_Release(devices);
  if (ready) CloseHandle(ready);
  if (SUCCEEDED(com)) CoUninitialize();
  MicRelease(c->mic);
  CaptureRelease(c);
  return 0;
}

EXPORT void* ovr_Microphone_Create(void) {
  Mic* m = calloc(1, sizeof(Mic));
  if (!m) return NULL;
  InitializeCriticalSection(&m->lock);
  m->refs = 1;
  Log("ovr_Microphone_Create (stand-in, WASAPI capture)");
  return m;
}

EXPORT void ovr_Microphone_Start(void* h) {
  Mic* m = h;
  if (!m) return;
  EnterCriticalSection(&m->lock);
  if (!m->current) {
    Capture* c = calloc(1, sizeof(Capture));
    HANDLE stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE thread = NULL;
    if (c && stop) {
      c->mic = m;
      c->stop = stop;
      c->refs = 2;  // m->current and the thread
      InterlockedIncrement(&m->refs);
      m->current = c;
      m->head = m->count = 0;
      m->read = 0;
      thread = CreateThread(NULL, 0, CaptureThread, c, 0, NULL);
      if (!thread) {
        m->current = NULL;
        InterlockedDecrement(&m->refs);
      }
    }
    if (thread) {
      CloseHandle(thread);
    } else {
      Log("microphone: could not start the capture thread (%lu)", GetLastError());
      if (stop) CloseHandle(stop);
      free(c);
    }
  }
  LeaveCriticalSection(&m->lock);
}

EXPORT void ovr_Microphone_Stop(void* h) {
  Mic* m = h;
  if (!m) return;
  EnterCriticalSection(&m->lock);
  Capture* c = m->current;
  m->current = NULL;
  m->head = m->count = 0;
  LeaveCriticalSection(&m->lock);
  if (!c) return;
  SetEvent(c->stop);
  CaptureRelease(c);
}

EXPORT void ovr_Microphone_Destroy(void* h) {
  if (!h) return;
  ovr_Microphone_Stop(h);
  MicRelease(h);
}

EXPORT size_t ovr_Microphone_GetPCM(void* h, int16_t* out, size_t n) {
  Mic* m = h;
  if (!m || !out) return 0;
  EnterCriticalSection(&m->lock);
  ULONGLONG now = GetTickCount64();
  if (now - m->lastRead > MIC_IDLE_MS && m->count > MIC_FRESH) {
    // The game was not recording: what was said before the talk button went down is not sent.
    m->head = (m->head + m->count - MIC_FRESH) % MIC_RING;
    m->count = MIC_FRESH;
  }
  m->lastRead = now;
  size_t got = n < m->count ? n : m->count;
  for (size_t i = 0; i < got; ++i) out[i] = m->ring[(m->head + i) % MIC_RING];
  m->head = (m->head + got) % MIC_RING;
  m->count -= got;
  m->read += got;
  LeaveCriticalSection(&m->lock);
  return got;
}

#endif
