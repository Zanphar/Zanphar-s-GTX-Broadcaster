// Isolates the MF event-queue crash: create a real queue via
// MFCreateEventQueue, then QueueEvent with VT_EMPTY and VT_UNKNOWN payloads
// through the corrected vtable layout. Prints which step crashes.
// Usage: qtest.exe
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <cstdio>
// Uses MinGW's IMFMediaEventQueue order, now verified correct against the
// Rust bindings + Wine IDL: Get, Begin, End, QueueEvent(pEvent),
// QueueEventParamVar, QueueEventParamUnk, Shutdown.

class Dummy : public IUnknown {
    LONG m_ref = 1;
public:
    STDMETHODIMP QueryInterface(REFIID id, void** p) {
        if (!p) return E_POINTER;
        if (id == IID_IUnknown) { *p = this; AddRef(); return S_OK; }
        *p = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { printf("dummy AddRef\n"); fflush(stdout); return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() { printf("dummy Release\n"); fflush(stdout); LONG n = InterlockedDecrement(&m_ref); if (!n) delete this; return n; }
};

int main() {
    CoInitialize(nullptr);
    MFStartup(MF_VERSION);
    printf("creating queue...\n"); fflush(stdout);
    IMFMediaEventQueue* q = nullptr;
    HRESULT hr = MFCreateEventQueue(&q);
    printf("queue=%p hr=%08lx\n", q, hr); fflush(stdout);
    if (SUCCEEDED(hr) && q) {
        PROPVARIANT v;
        PropVariantInit(&v);
        printf("queue VT_EMPTY...\n"); fflush(stdout);
        hr = q->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &v);
        printf("empty hr=%08lx\n", hr); fflush(stdout);
        Dummy* d = new Dummy();
        v.vt = VT_UNKNOWN; v.punkVal = d; d->AddRef();
        printf("queue VT_UNKNOWN...\n"); fflush(stdout);
        hr = q->QueueEventParamVar(MENewStream, GUID_NULL, S_OK, &v);
        printf("unk hr=%08lx\n", hr); fflush(stdout);
        PropVariantClear(&v);
        d->Release();
        printf("drain...\n"); fflush(stdout);
        for (int i = 0; i < 2; ++i) {
            IMFMediaEvent* e = nullptr;
            hr = q->GetEvent(MF_EVENT_FLAG_NO_WAIT, &e);
            printf("getevent hr=%08lx e=%p\n", hr, e); fflush(stdout);
            if (e) e->Release();
            else break;
        }
        printf("shutdown...\n"); fflush(stdout);
        hr = q->Shutdown();
        printf("shutdown hr=%08lx\n", hr); fflush(stdout);
        q->Release();
    }
    MFShutdown();
    CoUninitialize();
    printf("DONE\n");
    return 0;
}
