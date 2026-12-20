#pragma once

#include "capture.hpp"
#include <windows.h>
#include <dshow.h>
#include <dvdmedia.h>
#include <atomic>
#include <mutex>

namespace capture {
void free_media(AM_MEDIA_TYPE& media);
HRESULT copy_media(AM_MEDIA_TYPE& target, const AM_MEDIA_TYPE& source);

class Sink final : public IBaseFilter {
public:
    Sink(const AM_MEDIA_TYPE& expected, bool audio, Graph::Receiver receiver,
         const std::atomic<uint64_t>& diagnostic_generation);
    IPin* input();
    const AM_MEDIA_TYPE& media() const;

    STDMETHODIMP QueryInterface(REFIID iid, void** out) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    STDMETHODIMP GetClassID(CLSID* id) override;
    STDMETHODIMP Stop() override;
    STDMETHODIMP Pause() override;
    STDMETHODIMP Run(REFERENCE_TIME) override;
    STDMETHODIMP GetState(DWORD, FILTER_STATE* state) override;
    STDMETHODIMP SetSyncSource(IReferenceClock* clock) override;
    STDMETHODIMP GetSyncSource(IReferenceClock** clock) override;
    STDMETHODIMP EnumPins(IEnumPins** pins) override;
    STDMETHODIMP FindPin(LPCWSTR id, IPin** pin) override;
    STDMETHODIMP QueryFilterInfo(FILTER_INFO* info) override;
    STDMETHODIMP JoinFilterGraph(IFilterGraph* graph, LPCWSTR name) override;
    STDMETHODIMP QueryVendorInfo(LPWSTR*) override;

private:
    class Input;
    ~Sink();
    std::atomic<ULONG> refs_{1};
    std::atomic<FILTER_STATE> state_{State_Stopped};
    IReferenceClock* clock_{};
    IFilterGraph* graph_{};
    std::wstring name_;
    AM_MEDIA_TYPE expected_{};
    Input* pin_{};
    Graph::Receiver receive_;
    bool audio_;
    const std::atomic<uint64_t>& diagnostic_generation_;
};
} // namespace capture
