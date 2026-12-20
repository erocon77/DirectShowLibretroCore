#include "sink.hpp"
#include <wrl/client.h>
#include <cstring>
#include <new>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace capture {
void free_media(AM_MEDIA_TYPE& media) {
    CoTaskMemFree(media.pbFormat);
    if (media.pUnk) media.pUnk->Release();
    media = {};
}

HRESULT copy_media(AM_MEDIA_TYPE& target, const AM_MEDIA_TYPE& source) {
    AM_MEDIA_TYPE copy = source;
    copy.pbFormat = nullptr;
    if (source.cbFormat) {
        if (!source.pbFormat) return E_INVALIDARG;
        copy.pbFormat = static_cast<BYTE*>(CoTaskMemAlloc(source.cbFormat));
        if (!copy.pbFormat) return E_OUTOFMEMORY;
        memcpy(copy.pbFormat, source.pbFormat, source.cbFormat);
    }
    if (copy.pUnk) copy.pUnk->AddRef();
    free_media(target);
    target = copy;
    return S_OK;
}

class MediaEnum final : public IEnumMediaTypes {
public:
    explicit MediaEnum(const AM_MEDIA_TYPE& media) { copy_media(media_, media); }
    STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IEnumMediaTypes) return E_NOINTERFACE;
        *out = static_cast<IEnumMediaTypes*>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        auto count = --refs_;
        if (!count) delete this;
        return count;
    }
    STDMETHODIMP Next(ULONG count, AM_MEDIA_TYPE** out, ULONG* fetched) override {
        if (!out || (count != 1 && !fetched)) return E_POINTER;
        if (fetched) *fetched = 0;
        if (!count) return S_OK;
        if (done_) return S_FALSE;
        auto* type = static_cast<AM_MEDIA_TYPE*>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
        if (!type) return E_OUTOFMEMORY;
        *type = {};
        auto hr = copy_media(*type, media_);
        if (FAILED(hr)) { CoTaskMemFree(type); return hr; }
        *out = type;
        done_ = true;
        if (fetched) *fetched = 1;
        return count == 1 ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG count) override {
        if (!count) return S_OK;
        bool exhausted = done_;
        done_ = true;
        return !exhausted && count == 1 ? S_OK : S_FALSE;
    }
    STDMETHODIMP Reset() override { done_ = false; return S_OK; }
    STDMETHODIMP Clone(IEnumMediaTypes** out) override {
        if (!out) return E_POINTER;
        auto* clone = new (std::nothrow) MediaEnum(media_);
        if (!clone) return E_OUTOFMEMORY;
        clone->done_ = done_;
        *out = clone;
        return S_OK;
    }
private:
    ~MediaEnum() { free_media(media_); }
    std::atomic<ULONG> refs_{1};
    AM_MEDIA_TYPE media_{};
    bool done_{};
};

class PinEnum final : public IEnumPins {
public:
    explicit PinEnum(IPin* pin) : pin_(pin) {}
    STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IEnumPins) return E_NOINTERFACE;
        *out = static_cast<IEnumPins*>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        auto count = --refs_;
        if (!count) delete this;
        return count;
    }
    STDMETHODIMP Next(ULONG count, IPin** out, ULONG* fetched) override {
        if (!out || (count != 1 && !fetched)) return E_POINTER;
        if (fetched) *fetched = 0;
        if (!count) return S_OK;
        if (done_) return S_FALSE;
        *out = pin_.Get();
        (*out)->AddRef();
        done_ = true;
        if (fetched) *fetched = 1;
        return count == 1 ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG count) override {
        if (!count) return S_OK;
        bool exhausted = done_;
        done_ = true;
        return !exhausted && count == 1 ? S_OK : S_FALSE;
    }
    STDMETHODIMP Reset() override { done_ = false; return S_OK; }
    STDMETHODIMP Clone(IEnumPins** out) override {
        if (!out) return E_POINTER;
        auto* clone = new (std::nothrow) PinEnum(pin_.Get());
        if (!clone) return E_OUTOFMEMORY;
        clone->done_ = done_;
        *out = clone;
        return S_OK;
    }
private:
    std::atomic<ULONG> refs_{1};
    ComPtr<IPin> pin_;
    bool done_{};
};

class Sink::Input final : public IPin, public IMemInputPin {
public:
    explicit Input(Sink& owner) : owner_(owner) {}
    ~Input() { free_media(media_); }
    STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == IID_IPin) *out = static_cast<IPin*>(this);
        else if (iid == IID_IMemInputPin) *out = static_cast<IMemInputPin*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return owner_.AddRef(); }
    STDMETHODIMP_(ULONG) Release() override { return owner_.Release(); }
    STDMETHODIMP Connect(IPin*, const AM_MEDIA_TYPE*) override { return E_UNEXPECTED; }
    STDMETHODIMP ReceiveConnection(IPin* connector, const AM_MEDIA_TYPE* type) override {
        if (!connector || !type) return E_POINTER;
        if (peer_) return VFW_E_ALREADY_CONNECTED;
        PIN_DIRECTION direction;
        if (FAILED(connector->QueryDirection(&direction)) || direction != PINDIR_OUTPUT)
            return VFW_E_INVALID_DIRECTION;
        if (QueryAccept(type) != S_OK) return VFW_E_TYPE_NOT_ACCEPTED;
        auto hr = copy_media(media_, *type);
        if (SUCCEEDED(hr)) peer_ = connector;
        return hr;
    }
    STDMETHODIMP Disconnect() override {
        if (owner_.state_ != State_Stopped) return VFW_E_NOT_STOPPED;
        if (!peer_) return S_FALSE;
        peer_.Reset();
        allocator_.Reset();
        free_media(media_);
        return S_OK;
    }
    STDMETHODIMP ConnectedTo(IPin** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return peer_ ? peer_.CopyTo(out) : VFW_E_NOT_CONNECTED;
    }
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE* out) override {
        if (!out) return E_POINTER;
        *out = {};
        return peer_ ? copy_media(*out, media_) : VFW_E_NOT_CONNECTED;
    }
    STDMETHODIMP QueryPinInfo(PIN_INFO* info) override {
        if (!info) return E_POINTER;
        info->pFilter = &owner_;
        owner_.AddRef();
        info->dir = PINDIR_INPUT;
        wcscpy_s(info->achName, L"Capture input");
        return S_OK;
    }
    STDMETHODIMP QueryDirection(PIN_DIRECTION* out) override {
        if (!out) return E_POINTER;
        *out = PINDIR_INPUT;
        return S_OK;
    }
    STDMETHODIMP QueryId(LPWSTR* out) override {
        if (!out) return E_POINTER;
        *out = static_cast<LPWSTR>(CoTaskMemAlloc(3 * sizeof(wchar_t)));
        if (!*out) return E_OUTOFMEMORY;
        memcpy(*out, L"In", 3 * sizeof(wchar_t));
        return S_OK;
    }
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE* type) override {
        if (!type) return E_POINTER;
        const auto& expected = owner_.expected_;
        return type->majortype == expected.majortype && type->subtype == expected.subtype &&
               type->formattype == expected.formattype && type->pbFormat &&
               type->cbFormat >= expected.cbFormat ? S_OK : S_FALSE;
    }
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes** out) override {
        if (!out) return E_POINTER;
        *out = new (std::nothrow) MediaEnum(owner_.expected_);
        return *out ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP QueryInternalConnections(IPin**, ULONG*) override { return E_NOTIMPL; }
    STDMETHODIMP EndOfStream() override { return S_OK; }
    STDMETHODIMP BeginFlush() override { flushing_ = true; return S_OK; }
    STDMETHODIMP EndFlush() override { flushing_ = false; return S_OK; }
    STDMETHODIMP NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return S_OK; }
    STDMETHODIMP GetAllocator(IMemAllocator** out) override {
        if (!out) return E_POINTER;
        if (!allocator_) {
            auto hr = CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(allocator_.ReleaseAndGetAddressOf()));
            if (FAILED(hr)) return hr;
        }
        return allocator_.CopyTo(out);
    }
    STDMETHODIMP NotifyAllocator(IMemAllocator* allocator, BOOL) override {
        if (!allocator) return E_POINTER;
        allocator_ = allocator;
        return S_OK;
    }
    STDMETHODIMP GetAllocatorRequirements(ALLOCATOR_PROPERTIES*) override { return E_NOTIMPL; }
    STDMETHODIMP Receive(IMediaSample* source) override {
        if (!source) return E_POINTER;
        const auto generation = owner_.audio_ ? 0 : owner_.diagnostic_generation_.load(std::memory_order_relaxed);
        Sample sample;
        if (generation & 1) {
            sample.diagnostic_generation = generation;
            sample.sink_entry = Clock::now();
        }
        if (flushing_) return S_FALSE;
        if (owner_.state_ == State_Stopped) return VFW_E_WRONG_STATE;
        BYTE* data{};
        auto length = source->GetActualDataLength();
        if (length <= 0 || length > source->GetSize() || length > 128 * 1024 * 1024 ||
            FAILED(source->GetPointer(&data)) || !data) return S_OK;
        sample.discontinuity = source->IsDiscontinuity() == S_OK;
        if (FAILED(source->GetTime(&sample.start, &sample.end))) sample.start = sample.end = -1;
        AM_MEDIA_TYPE* changed = nullptr;
        if (source->GetMediaType(&changed) == S_OK && changed) {
            sample.type_changed = true;
            free_media(*changed);
            CoTaskMemFree(changed);
        }
        ComPtr<IMediaSample2> extended;
        if (!owner_.audio_ && SUCCEEDED(source->QueryInterface(IID_PPV_ARGS(&extended)))) {
            AM_SAMPLE2_PROPERTIES properties{};
            if (SUCCEEDED(extended->GetProperties(sizeof(properties), reinterpret_cast<BYTE*>(&properties)))) {
                const auto flags = properties.dwTypeSpecificFlags;
                switch (flags & AM_VIDEO_FLAG_FIELD_MASK) {
                case AM_VIDEO_FLAG_FIELD1: sample.parity = 0; break;
                case AM_VIDEO_FLAG_FIELD2: sample.parity = 1; break;
                }
                if (flags & AM_VIDEO_FLAG_FIELD1FIRST) sample.first_parity = 0;
                else if (flags & (AM_VIDEO_FLAG_REPEAT_FIELD | AM_VIDEO_FLAG_WEAVE))
                    sample.first_parity = 1;
                sample.repeat = (flags & AM_VIDEO_FLAG_REPEAT_FIELD) != 0;
            }
        }
        try {
            if (!sample.type_changed) {
                if (sample.diagnostic_generation) sample.copy_begin = Clock::now();
                sample.data.assign(data, data + length);
                if (sample.diagnostic_generation) sample.copy_end = Clock::now();
            }
            owner_.receive_(owner_.audio_, std::move(sample));
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }
    STDMETHODIMP ReceiveMultiple(IMediaSample** samples, long count, long* done) override {
        if (!samples || !done) return E_POINTER;
        for (*done = 0; *done < count; ++*done) {
            auto hr = Receive(samples[*done]);
            if (hr != S_OK) return hr;
        }
        return S_OK;
    }
    STDMETHODIMP ReceiveCanBlock() override { return S_OK; }

    AM_MEDIA_TYPE media_{};
private:
    Sink& owner_;
    ComPtr<IPin> peer_;
    ComPtr<IMemAllocator> allocator_;
    std::atomic<bool> flushing_{};
};

Sink::Sink(const AM_MEDIA_TYPE& expected, bool audio, Graph::Receiver receiver,
           const std::atomic<uint64_t>& diagnostic_generation)
    : receive_(std::move(receiver)), audio_(audio), diagnostic_generation_(diagnostic_generation) {
    pin_ = new Input(*this);
    if (FAILED(copy_media(expected_, expected))) {
        delete pin_;
        throw std::bad_alloc();
    }
}
Sink::~Sink() {
    delete pin_;
    if (clock_) clock_->Release();
    free_media(expected_);
}
IPin* Sink::input() { return pin_; }
const AM_MEDIA_TYPE& Sink::media() const { return pin_->media_; }
STDMETHODIMP Sink::QueryInterface(REFIID iid, void** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (iid != IID_IUnknown && iid != IID_IBaseFilter && iid != IID_IMediaFilter &&
        iid != IID_IPersist) return E_NOINTERFACE;
    *out = static_cast<IBaseFilter*>(this);
    AddRef();
    return S_OK;
}
STDMETHODIMP_(ULONG) Sink::AddRef() { return ++refs_; }
STDMETHODIMP_(ULONG) Sink::Release() {
    auto count = --refs_;
    if (!count) delete this;
    return count;
}
STDMETHODIMP Sink::GetClassID(CLSID* id) {
    if (!id) return E_POINTER;
    *id = CLSID_NULL;
    return S_OK;
}
STDMETHODIMP Sink::Stop() { state_ = State_Stopped; return S_OK; }
STDMETHODIMP Sink::Pause() { state_ = State_Paused; return S_OK; }
STDMETHODIMP Sink::Run(REFERENCE_TIME) { state_ = State_Running; return S_OK; }
STDMETHODIMP Sink::GetState(DWORD, FILTER_STATE* out) {
    if (!out) return E_POINTER;
    *out = state_;
    return S_OK;
}
STDMETHODIMP Sink::SetSyncSource(IReferenceClock* clock) {
    if (clock) clock->AddRef();
    if (clock_) clock_->Release();
    clock_ = clock;
    return S_OK;
}
STDMETHODIMP Sink::GetSyncSource(IReferenceClock** out) {
    if (!out) return E_POINTER;
    *out = clock_;
    if (clock_) clock_->AddRef();
    return S_OK;
}
STDMETHODIMP Sink::EnumPins(IEnumPins** out) {
    if (!out) return E_POINTER;
    *out = new (std::nothrow) PinEnum(pin_);
    return *out ? S_OK : E_OUTOFMEMORY;
}
STDMETHODIMP Sink::FindPin(LPCWSTR id, IPin** out) {
    if (!id || !out) return E_POINTER;
    *out = nullptr;
    if (wcscmp(id, L"In")) return VFW_E_NOT_FOUND;
    *out = pin_;
    AddRef();
    return S_OK;
}
STDMETHODIMP Sink::QueryFilterInfo(FILTER_INFO* info) {
    if (!info) return E_POINTER;
    wcsncpy_s(info->achName, name_.c_str(), _TRUNCATE);
    info->pGraph = graph_;
    if (graph_) graph_->AddRef();
    return S_OK;
}
STDMETHODIMP Sink::JoinFilterGraph(IFilterGraph* graph, LPCWSTR name) {
    graph_ = graph;
    name_ = name ? name : L"";
    return S_OK;
}
STDMETHODIMP Sink::QueryVendorInfo(LPWSTR*) { return E_NOTIMPL; }
} // namespace capture
