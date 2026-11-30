// VERIFIED VTABLE TRUTH (do not "fix" this again).
//
// An earlier revision of this file claimed MinGW's mfobjects.h orders
// IMFMediaEventGenerator/IMFMediaEventQueue methods wrong (GetEvent first)
// and re-declared them in SDK order (BeginGetEvent first). That claim was
// WRONG and caused real crashes: calling slot 6 with a (type,guid,hr,value)
// tuple invokes the real QueueEvent(IMFMediaEvent*) with garbage.
//
// Ground truth, confirmed three ways (Microsoft windows-rs bindings,
// Wine's mfobjects.idl, Microsoft Learn method pages):
//   IMFMediaEventGenerator: GetEvent(3), BeginGetEvent(4), EndGetEvent(5),
//       QueueEvent(Met,guid,hr,pv)(6).  — exactly MinGW's order.
//   IMFMediaEventQueue: GetEvent(3), BeginGetEvent(4), EndGetEvent(5),
//       QueueEvent(pEvent)(6), QueueEventParamVar(7), QueueEventParamUnk(8),
//       Shutdown(9).  — exactly MinGW's order.
//
// So: use MinGW's IMFMediaEventGenerator / IMFMediaEventQueue /
// IMFMediaStream / IMFMediaSource / IMFMediaTypeHandler declarations
// directly. The IID *values* were never in doubt. The structs below are
// kept only as documentation of the verified slot assignments.
#pragma once
#include <windows.h>

// IKsControl, hand-declared with the exact SDK vtable + IID.
// (ks.h gates its IKsControl block on _UNKNOWN_H_ /
// __IUnknown_INTERFACE_DEFINED__, which this MinGW setup never satisfies
// at ks.h inclusion — verified in preprocessed output — while the KS
// property structs ARE declared. To stay independent of that quirk, the
// parameter structs are taken as void*: identical ABI, all pointers.)
// SDK layout: IUnknown (0-2), KsProperty (3), KsMethod (4), KsEvent (5).
// IID_IKsControl = 28F54685-06FD-11D2-B27A-00A0C9223196.
static const GUID IID_IMyKsControl =
    { 0x28F54685, 0x06FD, 0x11D2, { 0xB2, 0x7A, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } };
struct IMyKsControl : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE KsProperty(void* prop, ULONG propLen,
        void* data, ULONG dataLen, ULONG* retBytes) = 0;
    virtual HRESULT STDMETHODCALLTYPE KsMethod(void* method, ULONG methodLen,
        void* data, ULONG dataLen, ULONG* retBytes) = 0;
    virtual HRESULT STDMETHODCALLTYPE KsEvent(void* event, ULONG eventLen,
        void* data, ULONG dataLen, ULONG* retBytes) = 0;
};

// IMFMediaStream2, hand-declared (absent from this MinGW's headers).
// SDK: IMFMediaStream + SetStreamState / GetStreamState (slots 10, 11).
// IID = C5BC37D6-75C7-46A1-A132-81B5F723C20F.
static const GUID IID_IMyMediaStream2 =
    { 0xC5BC37D6, 0x75C7, 0x46A1, { 0xA1, 0x32, 0x81, 0xB5, 0xF7, 0x23, 0xC2, 0x0F } };
struct IMyMediaStream2 : public IMFMediaStream {
    virtual HRESULT STDMETHODCALLTYPE SetStreamState(MF_STREAM_STATE v) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStreamState(MF_STREAM_STATE* v) = 0;
};

// IMFMediaSource2, hand-declared (absent from this MinGW).
// SDK (mfidl.h): IMFMediaSourceEx + SetMediaType(streamId, type).
// IID = FBB03414-D13B-4786-8319-5AC51FC0A136.
// The Frame Server QIs the source for this IID right after
// CreatePresentationDescriptor; answering E_NOINTERFACE made its Start fail
// with 0x80070057 before our own Start was ever called.
static const GUID IID_IMyMediaSource2 =
    { 0xFBB03414, 0xD13B, 0x4786, { 0x83, 0x19, 0x5A, 0xC5, 0x1F, 0xC0, 0xA1, 0x36 } };
struct IMyMediaSource2 : public IMFMediaSourceEx {
    virtual HRESULT STDMETHODCALLTYPE SetMediaType(DWORD dwStreamID,
        IMFMediaType* pMediaType) = 0;
};

// IMFRealTimeClientEx, hand-declared (absent from this MinGW).
// SDK (mfidl.h): RegisterThreadsEx / UnregisterThreads / SetWorkQueueEx.
// IID = 03910848-AB16-4611-B100-17B88AE2F248. The Frame Server QIs this
// before CreatePresentationDescriptor to place the source on its work queue.
static const GUID IID_IMyRealTimeClientEx =
    { 0x03910848, 0xAB16, 0x4611, { 0xB1, 0x00, 0x17, 0xB8, 0x8A, 0xE2, 0xF2, 0x48 } };
struct IMyRealTimeClientEx : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE RegisterThreadsEx(DWORD* pdwTaskIndex,
        LPCWSTR wszClassName, LONG lBasePriority) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnregisterThreads(void) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetWorkQueueEx(
        DWORD dwMultithreadedWorkQueueId, LONG lWorkItemBasePriority) = 0;
};

// IMFSampleAllocatorControl, hand-declared (absent from this MinGW).
// SDK: IUnknown + SetDefaultAllocator / GetAllocatorUsage (slots 3, 4).
// IID = DA62B958-3A38-4A97-BD27-149C640C0771.
// MFSampleAllocatorUsage: UsesProvidedAllocator=0, UsesCustomAllocator=1,
// DoesNotAllocate=2.
static const GUID IID_IMySampleAllocatorControl =
    { 0xDA62B958, 0x3A38, 0x4A97, { 0xBD, 0x27, 0x14, 0x9C, 0x64, 0x0C, 0x07, 0x71 } };
struct IMySampleAllocatorControl : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetDefaultAllocator(DWORD outId,
        IUnknown* alloc) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAllocatorUsage(DWORD outId,
        DWORD* inId, int* usage) = 0;
};

// Attribute store the engine sees: the source hands the same object to the
// activator and to GetSourceAttributes, so keys set on the activate are the
// ones read back at Start. Forwards everything to an owned MF store.
// (Embedded as a private base in the source/stream; refcount unused there.)
#include <mfobjects.h>
#include <stdio.h>
struct VcamAttrWatch : public IMFAttributes {
    LONG m_ref = 1;
    IMFAttributes* m_inner = nullptr;
    const char* m_tag = "?";
    VcamAttrWatch(const char* tag) : m_tag(tag) {
        MFCreateAttributes(&m_inner, 16);
    }
    void* dbgInner() { return (void*)m_inner; }
    virtual ~VcamAttrWatch() { if (m_inner) m_inner->Release(); }
    STDMETHODIMP QueryInterface(REFIID id, void** p) override {
        if (!p) return E_POINTER;
        if (id == IID_IUnknown || id == IID_IMFAttributes) {
            *p = static_cast<IMFAttributes*>(this);
            AddRef();
            return S_OK;
        }
        *p = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG n = InterlockedDecrement(&m_ref);
        if (!n) delete this;
        return n;
    }
    STDMETHODIMP GetItem(REFGUID k, PROPVARIANT* v) override { HRESULT hr = m_inner ? m_inner->GetItem(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) override { HRESULT hr = m_inner ? m_inner->GetItemType(k, t) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* eq) override { HRESULT hr = m_inner ? m_inner->CompareItem(k, v, eq) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP Compare(IMFAttributes* o, MF_ATTRIBUTES_MATCH_TYPE mt, BOOL* eq) override { HRESULT hr = m_inner ? m_inner->Compare(o, mt, eq) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetUINT32(REFGUID k, UINT32* v) override { HRESULT hr = m_inner ? m_inner->GetUINT32(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetUINT64(REFGUID k, UINT64* v) override { HRESULT hr = m_inner ? m_inner->GetUINT64(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetDouble(REFGUID k, double* v) override { HRESULT hr = m_inner ? m_inner->GetDouble(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetGUID(REFGUID k, GUID* v) override { HRESULT hr = m_inner ? m_inner->GetGUID(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetStringLength(REFGUID k, UINT32* n) override { HRESULT hr = m_inner ? m_inner->GetStringLength(k, n) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetString(REFGUID k, LPWSTR v, UINT32 n, UINT32* l) override { HRESULT hr = m_inner ? m_inner->GetString(k, v, n, l) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetAllocatedString(REFGUID k, LPWSTR* v, UINT32* l) override { HRESULT hr = m_inner ? m_inner->GetAllocatedString(k, v, l) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetBlobSize(REFGUID k, UINT32* n) override { HRESULT hr = m_inner ? m_inner->GetBlobSize(k, n) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetBlob(REFGUID k, UINT8* b, UINT32 n, UINT32* l) override { HRESULT hr = m_inner ? m_inner->GetBlob(k, b, n, l) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* l) override { HRESULT hr = m_inner ? m_inner->GetAllocatedBlob(k, b, l) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetUnknown(REFGUID k, REFIID id, LPVOID* o) override {
        return m_inner ? m_inner->GetUnknown(k, id, o) : MF_E_SHUTDOWN;
    }
    STDMETHODIMP SetItem(REFGUID k, REFPROPVARIANT v) override { HRESULT hr = m_inner ? m_inner->SetItem(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP DeleteItem(REFGUID k) override { HRESULT hr = m_inner ? m_inner->DeleteItem(k) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP DeleteAllItems() override { HRESULT hr = m_inner ? m_inner->DeleteAllItems() : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP SetUINT32(REFGUID k, UINT32 v) override { HRESULT hr = m_inner ? m_inner->SetUINT32(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP SetUINT64(REFGUID k, UINT64 v) override { HRESULT hr = m_inner ? m_inner->SetUINT64(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP SetDouble(REFGUID k, double v) override { HRESULT hr = m_inner ? m_inner->SetDouble(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP SetGUID(REFGUID k, REFGUID v) override { HRESULT hr = m_inner ? m_inner->SetGUID(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP SetString(REFGUID k, LPCWSTR v) override { HRESULT hr = m_inner ? m_inner->SetString(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP SetBlob(REFGUID k, const UINT8* b, UINT32 n) override { HRESULT hr = m_inner ? m_inner->SetBlob(k, b, n) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP SetUnknown(REFGUID k, IUnknown* o) override { HRESULT hr = m_inner ? m_inner->SetUnknown(k, o) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP LockStore() override { HRESULT hr = m_inner ? m_inner->LockStore() : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP UnlockStore() override { HRESULT hr = m_inner ? m_inner->UnlockStore() : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetCount(UINT32* n) override { HRESULT hr = m_inner ? m_inner->GetCount(n) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override { HRESULT hr = m_inner ? m_inner->GetItemByIndex(i, k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP CopyAllItems(IMFAttributes* d) override { HRESULT hr = m_inner ? m_inner->CopyAllItems(d) : MF_E_SHUTDOWN; return hr; }
};

// Sensor-profile contract, hand-declared (absent from this MinGW).
// Values verified against Microsoft's Camera Profile V2 interface docs.
// MF_DEVICEMFT_SENSORPROFILE_COLLECTION (attr key):
//   {36EBDC44-B12C-441B-89F4-08B2F41A9CFC}
static const GUID kAttrSensorProfiles =
    { 0x36ebdc44, 0xb12c, 0x441b, { 0x89, 0xf4, 0x08, 0xb2, 0xf4, 0x1a, 0x9c, 0xfc } };
// KSCAMERAPROFILE_Legacy (profile type for a <=30fps camera):
//   {B4894D81-62B7-4EEC-8740-80658C4A9D3E}
static const GUID kProfileLegacy =
    { 0xb4894d81, 0x62b7, 0x4eec, { 0x87, 0x40, 0x80, 0x65, 0x8c, 0x4a, 0x9d, 0x3e } };
// KSCAMERAPROFILE_HighFrameRate (values verified against the Windows SDK
// shared/ksmedia.h; VCamSample publishes BOTH profiles and the Frame
// Server's virtual-camera Start requires the pair):
//   {566E6113-8C35-48E7-B89F-D23FDC1219DC}
static const GUID kProfileHighFrameRate =
    { 0x566e6113, 0x8c35, 0x48e7, { 0xb8, 0x9f, 0xd2, 0x3f, 0xdc, 0x12, 0x19, 0xdc } };
struct SensorProfileId {
    GUID Type;
    UINT32 Index;
    UINT32 Unused;
};
// IMFSensorProfile (IUnknown + 4, IID 22F765D1-8DAB-4107-846D-56BAF72215E7).
static const GUID IID_IMySensorProfile =
    { 0x22f765d1, 0x8dab, 0x4107, { 0x84, 0x6d, 0x56, 0xba, 0xf7, 0x22, 0x15, 0xe7 } };
// The Frame Server's INTERNAL collection interface (undocumented). The
// engine QIs profile-collection objects for this IID instead of (or in
// addition to) the public one. Assumed vtable-compatible with
// IMFSensorProfileCollection (same method set, same order) — every method
// below logs its calls so any mismatch is visible immediately.
static const GUID IID_IMySensorProfilesInternal =
    { 0x9a9daaaa, 0x9774, 0x4732, { 0x84, 0x8e, 0x87, 0x39, 0x65, 0x5f, 0x2b, 0xa3 } };
struct IMySensorProfile : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetProfileId(SensorProfileId* id) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddProfileFilter(DWORD streamId,
        LPCWSTR filter) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsMediaTypeSupported(DWORD streamId,
        IMFMediaType* type, BOOL* ok) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddBlockedControl(LPCWSTR control) = 0;
};
// IMFSensorProfileCollection (IUnknown + 6,
// IID C95EA55B-0187-48BE-9353-8D2507662351).
static const GUID IID_IMySensorProfileCollection =
    { 0xc95ea55b, 0x0187, 0x48be, { 0x93, 0x53, 0x8d, 0x25, 0x07, 0x66, 0x23, 0x51 } };
struct IMySensorProfileCollection : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetProfileCount(UINT32* n) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProfile(UINT32 i,
        IMySensorProfile** p) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddProfile(IMySensorProfile* p) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindProfile(const SensorProfileId* id,
        IMySensorProfile** p) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveProfileByIndex(UINT32 i) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveProfile(const SensorProfileId* id) = 0;
};

// IMFMediaEventGenerator (MinGW order == true order):
//   3 GetEvent, 4 BeginGetEvent, 5 EndGetEvent, 6 QueueEvent(tuple).
// IMFMediaEventQueue (MinGW order == true order):
//   3 GetEvent, 4 BeginGetEvent, 5 EndGetEvent, 6 QueueEvent(pEvent),
//   7 QueueEventParamVar, 8 QueueEventParamUnk, 9 Shutdown.
