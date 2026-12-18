// SPDX-License-Identifier: GPL-3.0-or-later

#include "sink.hpp"
#include <wrl/client.h>
#include <ks.h>
#include <ksmedia.h>
#include <mmreg.h>
#include <mmsystem.h>
#include <mmddk.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devpkey.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <memory>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace capture {
namespace {
struct Media {
    AM_MEDIA_TYPE value{};
    ~Media() { free_media(value); }
};
struct Device {
    Choice choice;
    std::wstring identity;
    ComPtr<IMoniker> moniker;
    GUID container{};
};
struct Format {
    Choice choice;
    std::unique_ptr<Media> media;
};
struct Output {
    Choice choice;
    ComPtr<IPin> pin;
    bool capture{};
};

std::string utf8(const wchar_t* value) {
    if (!value || !*value) return {};
    auto size = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string out(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, value, -1, out.data(), size, nullptr, nullptr);
    out.pop_back();
    return out;
}
std::string key(const std::string& value) {
    uint64_t id = 14695981039346656037ull;
    for (unsigned char ch : value) id = (id ^ ch) * 1099511628211ull;
    char output[20];
    sprintf_s(output, "%016llx", static_cast<unsigned long long>(id));
    return output;
}
std::string hr_message(const std::string& action, HRESULT hr) {
    char code[20];
    sprintf_s(code, "0x%08lx", static_cast<unsigned long>(hr));
    return action + " (" + code + ")";
}

std::wstring wave_interface(UINT index) {
    auto handle = reinterpret_cast<HWAVEIN>(static_cast<UINT_PTR>(index));
    ULONG bytes{};
    if (waveInMessage(handle, DRV_QUERYDEVICEINTERFACESIZE,
                      reinterpret_cast<DWORD_PTR>(&bytes), 0) != MMSYSERR_NOERROR ||
        bytes < sizeof(wchar_t) || bytes > 65536) return {};
    std::vector<wchar_t> name(bytes / sizeof(wchar_t) + 1);
    if (waveInMessage(handle, DRV_QUERYDEVICEINTERFACE,
                      reinterpret_cast<DWORD_PTR>(name.data()), bytes) != MMSYSERR_NOERROR) return {};
    return name.data();
}

GUID container_id(const std::wstring& identity) {
    wchar_t instance[MAX_DEVICE_ID_LEN]{};
    DEVPROPTYPE type{};
    ULONG bytes = sizeof(instance);
    if (CM_Get_Device_Interface_PropertyW(identity.c_str(), &DEVPKEY_Device_InstanceId, &type,
        reinterpret_cast<PBYTE>(instance), &bytes, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_STRING) return {};
    DEVINST node{};
    if (CM_Locate_DevNodeW(&node, instance, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return {};
    GUID container{};
    bytes = sizeof(container);
    if (CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_ContainerId, &type,
        reinterpret_cast<PBYTE>(&container), &bytes, 0) != CR_SUCCESS || type != DEVPROP_TYPE_GUID) return {};
    return container;
}

std::vector<Device> devices(const GUID& category) {
    ComPtr<ICreateDevEnum> system;
    ComPtr<IEnumMoniker> enumerator;
    if (FAILED(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&system))) ||
        system->CreateClassEnumerator(category, &enumerator, 0) != S_OK) return {};
    std::vector<Device> found;
    ComPtr<IMoniker> moniker;
    while (enumerator->Next(1, moniker.ReleaseAndGetAddressOf(), nullptr) == S_OK) {
        ComPtr<IBindCtx> context;
        LPOLESTR name = nullptr;
        if (FAILED(CreateBindCtx(0, &context)) ||
            FAILED(moniker->GetDisplayName(context.Get(), nullptr, &name)) || !name) continue;
        std::wstring identity = name;
        CoTaskMemFree(name);
        if (identity.rfind(L"@device:pnp:", 0) == 0) identity.erase(0, 12);
        std::string label;
        ComPtr<IPropertyBag> properties;
        if (SUCCEEDED(moniker->BindToStorage(context.Get(), nullptr, IID_PPV_ARGS(&properties)))) {
            VARIANT value;
            VariantInit(&value);
            if (SUCCEEDED(properties->Read(L"FriendlyName", &value, nullptr)) && value.vt == VT_BSTR)
                label = utf8(value.bstrVal);
            VariantClear(&value);
            if (SUCCEEDED(properties->Read(L"DevicePath", &value, nullptr)) && value.vt == VT_BSTR)
                identity = value.bstrVal;
            VariantClear(&value);
            if (category == CLSID_AudioInputDeviceCategory &&
                SUCCEEDED(properties->Read(L"WaveInID", &value, nullptr)) && value.vt == VT_I4 && value.lVal >= 0) {
                auto interface_path = wave_interface(static_cast<UINT>(value.lVal));
                if (!interface_path.empty()) identity = std::move(interface_path);
            }
            VariantClear(&value);
        }
        const auto id = key(utf8(identity.c_str()));
        if (label.empty()) label = utf8(identity.c_str());
        std::transform(identity.begin(), identity.end(), identity.begin(), towlower);
        auto container = container_id(identity);
        found.push_back({{id, label}, std::move(identity), moniker, container});
    }
    return found;
}

std::wstring usb_product(const std::wstring& identity) {
    const auto offset = identity.find(L"vid_");
    if (offset == std::wstring::npos || identity.size() < offset + 17 ||
        identity.compare(offset + 8, 5, L"&pid_")) return {};
    return identity.substr(offset, 17);
}

template<typename Entry>
const Entry* find_choice(const std::vector<Entry>& entries, const std::string& id) {
    auto it = std::find_if(entries.begin(), entries.end(), [&](const auto& item) {
        return item.choice.id == id;
    });
    return it == entries.end() ? nullptr : &*it;
}

bool parse_video(const AM_MEDIA_TYPE& media, VideoFormat& format) {
    if (media.majortype != MEDIATYPE_Video || !media.pbFormat) return false;
    const BITMAPINFOHEADER* bmi{};
    REFERENCE_TIME interval{};
    if (media.formattype == FORMAT_VideoInfo2 && media.cbFormat >= sizeof(VIDEOINFOHEADER2)) {
        auto& info = *reinterpret_cast<const VIDEOINFOHEADER2*>(media.pbFormat);
        bmi = &info.bmiHeader;
        interval = info.AvgTimePerFrame;
        format.interlaced = (info.dwInterlaceFlags & AMINTERLACE_IsInterlaced) != 0;
        format.one_field = (info.dwInterlaceFlags & AMINTERLACE_1FieldPerSample) != 0;
        if (format.interlaced)
            format.first_parity = (info.dwInterlaceFlags & AMINTERLACE_Field1First) ? 0 : 1;
        if (info.dwPictAspectRatioX && info.dwPictAspectRatioY)
            format.dar = double(info.dwPictAspectRatioX) / info.dwPictAspectRatioY;
        if (info.dwControlFlags & AMCONTROL_COLORINFO_PRESENT) {
            auto matrix = (info.dwControlFlags >> 15) & 7;
            auto range = (info.dwControlFlags >> 12) & 7;
            format.matrix = matrix == 1 ? 709 : matrix == 2 ? 601 : 0;
            format.range = range == 1 ? 2 : range == 2 ? 1 : 0;
        }
    } else if (media.formattype == FORMAT_VideoInfo && media.cbFormat >= sizeof(VIDEOINFOHEADER)) {
        auto& info = *reinterpret_cast<const VIDEOINFOHEADER*>(media.pbFormat);
        bmi = &info.bmiHeader;
        interval = info.AvgTimePerFrame;
    } else return false;

    if (bmi->biWidth <= 0 || bmi->biWidth > 8192 || !bmi->biHeight ||
        bmi->biHeight < -8192 || bmi->biHeight > 8192 || interval < 20000 ||
        interval > 10000000) return false;
    format.width = bmi->biWidth;
    format.height = std::abs(bmi->biHeight);
    format.fps = 10000000.0 / interval;
    if (media.subtype == MEDIASUBTYPE_YUY2) format.pixel = Pixel::Yuy2;
    else if (media.subtype == MEDIASUBTYPE_UYVY) format.pixel = Pixel::Uyvy;
    else if (media.subtype == MEDIASUBTYPE_NV12) format.pixel = Pixel::Nv12;
    else if (media.subtype == MEDIASUBTYPE_RGB24) format.pixel = Pixel::Bgr24;
    else if (media.subtype == MEDIASUBTYPE_RGB32) format.pixel = Pixel::Bgr32;
    else if (media.subtype == MEDIASUBTYPE_MJPG) format.pixel = Pixel::Mjpeg;
    else return false;
    const bool rgb = format.pixel == Pixel::Bgr24 || format.pixel == Pixel::Bgr32;
    if (!rgb && format.pixel != Pixel::Mjpeg && (format.width & 1)) return false;
    if (format.pixel == Pixel::Nv12 && (format.height & 1)) return false;
    format.bottom_up = rgb && bmi->biHeight > 0;
    if (format.pixel != Pixel::Mjpeg) {
        const unsigned bpp = format.pixel == Pixel::Bgr32 ? 4 : format.pixel == Pixel::Bgr24 ? 3 :
                             format.pixel == Pixel::Nv12 ? 1 : 2;
        format.pitch = rgb ? (format.width * bpp + 3) & ~3u : format.width * bpp;
        const auto lines = format.pixel == Pixel::Nv12 ? format.height * 3 / 2 : format.height;
        if (bmi->biSizeImage >= lines * format.pitch && bmi->biSizeImage % lines == 0)
            format.pitch = bmi->biSizeImage / lines;
        if (format.pitch > 65536) return false;
    }
    return true;
}

bool parse_audio(const AM_MEDIA_TYPE& media, AudioFormat& format) {
    if (media.majortype != MEDIATYPE_Audio || media.formattype != FORMAT_WaveFormatEx ||
        !media.pbFormat || media.cbFormat < sizeof(PCMWAVEFORMAT)) return false;
    auto& info = *reinterpret_cast<const WAVEFORMATEX*>(media.pbFormat);
    format.floating = info.wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    format.valid_bits = info.wBitsPerSample;
    if (info.wFormatTag == WAVE_FORMAT_EXTENSIBLE && media.cbFormat >= sizeof(WAVEFORMATEXTENSIBLE)) {
        const auto& ext = *reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(media.pbFormat);
        if (ext.SubFormat != KSDATAFORMAT_SUBTYPE_PCM && ext.SubFormat != KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)
            return false;
        format.floating = ext.SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
        if (ext.Samples.wValidBitsPerSample) format.valid_bits = ext.Samples.wValidBitsPerSample;
    } else if (info.wFormatTag != WAVE_FORMAT_PCM && !format.floating) return false;
    if ((info.nChannels != 1 && info.nChannels != 2) || info.nSamplesPerSec < 8000 ||
        info.nSamplesPerSec > 192000 || !format.valid_bits || format.valid_bits > info.wBitsPerSample ||
        (info.wBitsPerSample != 8 && info.wBitsPerSample != 16 &&
         info.wBitsPerSample != 24 && info.wBitsPerSample != 32) ||
        (format.floating && info.wBitsPerSample != 32) ||
        info.nBlockAlign != info.nChannels * info.wBitsPerSample / 8) return false;
    format.rate = info.nSamplesPerSec;
    format.bits = info.wBitsPerSample;
    format.channels = info.nChannels;
    format.align = info.nBlockAlign;
    return true;
}

std::string format_label(const AM_MEDIA_TYPE& media, bool audio) {
    char label[128];
    if (audio) {
        AudioFormat format;
        if (!parse_audio(media, format)) return {};
        sprintf_s(label, "%u Hz %u-bit %s, %s", format.rate, format.valid_bits,
                  format.floating ? "float" : "PCM", format.channels == 1 ? "mono" : "stereo");
    } else {
        VideoFormat format;
        if (!parse_video(media, format)) return {};
        sprintf_s(label, "%ux%u @ %.6g fps %s%s", format.width, format.height, format.fps,
                  pixel_name(format.pixel).c_str(), format.one_field ? " (field samples)" : "");
    }
    return label;
}

std::string format_id(const AM_MEDIA_TYPE& media, bool audio) {
    const auto label = format_label(media, audio);
    if (label.empty()) return {};
    // Include the exact interval. User-visible rates may round to the same text.
    REFERENCE_TIME interval{};
    if (!audio) {
        interval = media.formattype == FORMAT_VideoInfo2
            ? reinterpret_cast<const VIDEOINFOHEADER2*>(media.pbFormat)->AvgTimePerFrame
            : reinterpret_cast<const VIDEOINFOHEADER*>(media.pbFormat)->AvgTimePerFrame;
    }
    return key(label + "|" + std::to_string(interval) + "|" + std::to_string(media.formattype.Data1));
}

std::vector<Output> outputs(IBaseFilter* filter, const GUID& major) {
    std::vector<Output> out;
    ComPtr<IEnumPins> pins;
    if (FAILED(filter->EnumPins(&pins))) return out;
    ComPtr<IPin> pin;
    while (pins->Next(1, pin.ReleaseAndGetAddressOf(), nullptr) == S_OK) {
        PIN_DIRECTION direction;
        if (FAILED(pin->QueryDirection(&direction)) || direction != PINDIR_OUTPUT) continue;
        bool capture{}, preview{};
        ComPtr<IKsPropertySet> properties;
        if (SUCCEEDED(pin.As(&properties))) {
            GUID category{};
            DWORD returned{};
            if (SUCCEEDED(properties->Get(AMPROPSETID_Pin, AMPROPERTY_PIN_CATEGORY, nullptr, 0,
                                           &category, sizeof(category), &returned))) {
                capture = category == PIN_CATEGORY_CAPTURE;
                preview = category == PIN_CATEGORY_PREVIEW;
            }
        }
        if (preview) continue;
        bool matches{};
        ComPtr<IAMStreamConfig> config;
        AM_MEDIA_TYPE* media{};
        if (SUCCEEDED(pin.As(&config)) && SUCCEEDED(config->GetFormat(&media)) && media) {
            matches = media->majortype == major;
            free_media(*media);
            CoTaskMemFree(media);
        }
        if (!matches) {
            ComPtr<IEnumMediaTypes> types;
            if (FAILED(pin->EnumMediaTypes(&types))) continue;
            while (types->Next(1, &media, nullptr) == S_OK) {
                matches |= media->majortype == major;
                free_media(*media);
                CoTaskMemFree(media);
                if (matches) break;
            }
        }
        if (!matches) continue;
        LPWSTR raw_id{};
        if (FAILED(pin->QueryId(&raw_id))) continue;
        auto id = utf8(raw_id);
        CoTaskMemFree(raw_id);
        PIN_INFO info{};
        auto label = id;
        if (SUCCEEDED(pin->QueryPinInfo(&info))) {
            label = utf8(info.achName);
            if (info.pFilter) info.pFilter->Release();
        }
        out.push_back({{key(id), label}, pin, capture});
    }
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.capture > b.capture;
    });
    return out;
}

std::vector<Format> formats(IPin* pin, bool audio) {
    std::vector<Format> out;
    auto take = [&](AM_MEDIA_TYPE* raw) {
        if (!raw) return;
        auto type = std::make_unique<Media>();
        type->value = *raw;
        CoTaskMemFree(raw);
        auto id = format_id(type->value, audio);
        if (id.empty() || find_choice(out, id)) return;
        auto label = format_label(type->value, audio);
        out.push_back({{std::move(id), std::move(label)}, std::move(type)});
    };
    ComPtr<IAMStreamConfig> config;
    AM_MEDIA_TYPE* media{};
    if (SUCCEEDED(pin->QueryInterface(IID_PPV_ARGS(&config)))) {
        if (SUCCEEDED(config->GetFormat(&media))) take(media);
        int count{}, size{};
        if (SUCCEEDED(config->GetNumberOfCapabilities(&count, &size)) &&
            count > 0 && count <= 4096 && size > 0 && size <= 65536) {
            std::vector<BYTE> caps(size);
            for (int index = 0; index < count; ++index) {
                media = nullptr;
                if (config->GetStreamCaps(index, &media, caps.data()) == S_OK) take(media);
            }
        }
    }
    ComPtr<IEnumMediaTypes> types;
    if (SUCCEEDED(pin->EnumMediaTypes(&types)))
        while (types->Next(1, &media, nullptr) == S_OK) take(media);
    if (!audio)
        std::stable_partition(out.begin(), out.end(), [](const auto& entry) {
            VideoFormat format;
            return parse_video(entry.media->value, format) && format.pixel != Pixel::Mjpeg;
        });
    return out;
}

std::string connector_name(long type) {
    switch (type) {
    case PhysConn_Video_Tuner: return "Tuner";
    case PhysConn_Video_Composite: return "Composite";
    case PhysConn_Video_SVideo: return "S-Video";
    case PhysConn_Video_RGB: return "RGB";
    case PhysConn_Video_YRYBY: return "Component";
    case PhysConn_Video_SerialDigital: return "Serial digital";
    case PhysConn_Audio_Line: return "Line";
    case PhysConn_Audio_Mic: return "Microphone";
    default: return "Connector " + std::to_string(type);
    }
}

struct Route {
    Choice choice;
    const Output* output{};
    long cross_input{-1}, cross_output{-1}, related{-1};
    struct Hop { ComPtr<IAMCrossbar> crossbar; long input, output; };
    std::vector<Hop> upstream;
};

ComPtr<IPin> crossbar_pin(IAMCrossbar* crossbar, PIN_DIRECTION wanted, long index) {
    ComPtr<IBaseFilter> filter;
    ComPtr<IEnumPins> pins;
    if (FAILED(crossbar->QueryInterface(IID_PPV_ARGS(&filter))) || FAILED(filter->EnumPins(&pins)))
        return {};
    ComPtr<IPin> pin;
    while (pins->Next(1, pin.ReleaseAndGetAddressOf(), nullptr) == S_OK) {
        PIN_DIRECTION direction;
        if (SUCCEEDED(pin->QueryDirection(&direction)) && direction == wanted && index-- == 0) return pin;
    }
    return {};
}

bool connected_output(IAMCrossbar* crossbar, long output) {
    auto pin = crossbar_pin(crossbar, PINDIR_OUTPUT, output);
    ComPtr<IPin> connected;
    return pin && SUCCEEDED(pin->ConnectedTo(&connected));
}

ComPtr<IAMCrossbar> upstream_crossbar(IAMCrossbar* current, long input, long& output) {
    auto pin = crossbar_pin(current, PINDIR_INPUT, input);
    ComPtr<IPin> upstream;
    if (!pin || FAILED(pin->ConnectedTo(&upstream))) return {};
    PIN_INFO info{};
    if (FAILED(upstream->QueryPinInfo(&info)) || !info.pFilter) return {};
    ComPtr<IBaseFilter> filter;
    filter.Attach(info.pFilter);
    ComPtr<IAMCrossbar> crossbar;
    if (FAILED(filter.As(&crossbar))) return {};
    long outputs{}, inputs{};
    if (FAILED(crossbar->get_PinCounts(&outputs, &inputs)) || outputs < 1 || outputs > 256) return {};
    for (output = 0; output < outputs; ++output) {
        auto candidate = crossbar_pin(crossbar.Get(), PINDIR_OUTPUT, output);
        if (candidate.Get() == upstream.Get()) return crossbar;
    }
    return {};
}

void expand_route(std::vector<Route>& routes, Route route, IAMCrossbar* crossbar, long input, bool audio) {
    long upstream_output{}, output_count{}, input_count{};
    auto upstream = upstream_crossbar(crossbar, input, upstream_output);
    if (!upstream || route.upstream.size() >= 8 ||
        FAILED(upstream->get_PinCounts(&output_count, &input_count)) || input_count < 1 || input_count > 256) {
        routes.push_back(std::move(route));
        return;
    }
    for (long index = 0; index < input_count && routes.size() < 4096; ++index) {
        long related{}, type{};
        if (upstream->CanRoute(upstream_output, index) != S_OK ||
            FAILED(upstream->get_CrossbarPinInfo(TRUE, index, &related, &type)) ||
            (type >= PhysConn_Audio_Tuner) != audio) continue;
        auto expanded = route;
        expanded.choice.id += "_" + std::to_string(upstream_output) + "_" + std::to_string(index);
        expanded.choice.label = connector_name(type) + " [" + std::to_string(index + 1) + "] / " + route.choice.label;
        expanded.upstream.push_back({upstream, index, upstream_output});
        expand_route(routes, std::move(expanded), upstream.Get(), index, audio);
    }
}

std::vector<Route> routes(const std::vector<Output>& pins, IAMCrossbar* crossbar, bool audio) {
    std::vector<Route> result;
    long output_count{}, input_count{};
    if (crossbar && SUCCEEDED(crossbar->get_PinCounts(&output_count, &input_count)) &&
        output_count >= 0 && output_count <= 256 && input_count >= 0 && input_count <= 256) {
        std::vector<long> connected;
        for (long output = 0; output < output_count; ++output)
            if (connected_output(crossbar, output)) connected.push_back(output);
        for (long input = 0; input < input_count && result.size() < 4096; ++input) {
            long related{}, type{};
            if (FAILED(crossbar->get_CrossbarPinInfo(TRUE, input, &related, &type)) ||
                (type >= PhysConn_Audio_Tuner) != audio) continue;
            for (long output = 0; output < output_count; ++output) {
                long output_related{}, output_type{};
                if (FAILED(crossbar->get_CrossbarPinInfo(FALSE, output, &output_related, &output_type)) ||
                    (output_type >= PhysConn_Audio_Tuner) != audio) continue;
                if (!connected.empty() && std::find(connected.begin(), connected.end(), output) == connected.end()) continue;
                if (crossbar->CanRoute(output, input) != S_OK) continue;
                for (const auto& pin : pins) {
                    auto id = pin.choice.id + "_" + std::to_string(input) + "_" + std::to_string(output);
                    auto label = connector_name(type) + " [" + std::to_string(input + 1) + "]";
                    if (pins.size() > 1) label += " / " + pin.choice.label;
                    expand_route(result, {{id, label}, &pin, input, output, related, {}},
                                 crossbar, input, audio);
                }
            }
        }
    }
    if (result.empty())
        for (const auto& pin : pins) result.push_back({pin.choice, &pin, -1, -1, -1, {}});
    return result;
}

HRESULT apply_route(const Route& route, IAMCrossbar* crossbar) {
    for (auto it = route.upstream.rbegin(); it != route.upstream.rend(); ++it) {
        auto hr = it->crossbar->Route(it->output, it->input);
        if (FAILED(hr)) return hr;
    }
    return route.cross_input >= 0 ? crossbar->Route(route.cross_output, route.cross_input) : S_OK;
}

const struct { long flag; const char* name; } standards[] = {
    {AnalogVideo_NTSC_M,"NTSC-M"}, {AnalogVideo_NTSC_M_J,"NTSC-J"}, {AnalogVideo_NTSC_433,"NTSC-4.43"},
    {AnalogVideo_PAL_B,"PAL-B"}, {AnalogVideo_PAL_D,"PAL-D"}, {AnalogVideo_PAL_G,"PAL-G"},
    {AnalogVideo_PAL_H,"PAL-H"}, {AnalogVideo_PAL_I,"PAL-I"}, {AnalogVideo_PAL_M,"PAL-M"},
    {AnalogVideo_PAL_N,"PAL-N"}, {AnalogVideo_PAL_N_COMBO,"PAL-Nc"}, {AnalogVideo_PAL_60,"PAL-60"},
    {AnalogVideo_SECAM_B,"SECAM-B"}, {AnalogVideo_SECAM_D,"SECAM-D"}, {AnalogVideo_SECAM_G,"SECAM-G"},
    {AnalogVideo_SECAM_H,"SECAM-H"}, {AnalogVideo_SECAM_K,"SECAM-K"},
    {AnalogVideo_SECAM_K1,"SECAM-K1"}, {AnalogVideo_SECAM_L,"SECAM-L"}, {AnalogVideo_SECAM_L1,"SECAM-L1"}
};
} // namespace

std::string pixel_name(Pixel pixel) {
    switch (pixel) {
    case Pixel::Yuy2: return "YUY2";
    case Pixel::Uyvy: return "UYVY";
    case Pixel::Nv12: return "NV12";
    case Pixel::Bgr24: return "RGB24";
    case Pixel::Bgr32: return "RGB32";
    case Pixel::Mjpeg: return "MJPEG";
    }
    return {};
}

struct Graph::Impl {
    explicit Impl(Receiver callback) : receive(std::move(callback)) {}
    Receiver receive;
    ComPtr<IGraphBuilder> graph;
    ComPtr<ICaptureGraphBuilder2> builder;
    ComPtr<IMediaControl> control;
    ComPtr<IMediaEvent> events;
    ComPtr<IGraphBuilder> audio_graph;
    ComPtr<IMediaControl> audio_control;
    ComPtr<IMediaEvent> audio_events;
    ComPtr<IPin> audio_output;
    ComPtr<Sink> audio_sink;

    HRESULT add(const Device& device, ComPtr<IBaseFilter>& filter, const wchar_t* name,
                IGraphBuilder* target) {
        auto hr = device.moniker->BindToObject(nullptr, nullptr, IID_PPV_ARGS(&filter));
        return FAILED(hr) ? hr : target->AddFilter(filter.Get(), name);
    }

    template<typename FormatType>
    std::string connect(IPin* pin, const Format& requested, bool audio, FormatType& actual,
                        bool (*parse)(const AM_MEDIA_TYPE&, FormatType&), IGraphBuilder* target) {
        auto type = &requested.media->value;
        ComPtr<IAMStreamConfig> config;
        if (SUCCEEDED(pin->QueryInterface(IID_PPV_ARGS(&config)))) {
            AM_MEDIA_TYPE* live{};
            bool already = false;
            if (SUCCEEDED(config->GetFormat(&live)) && live) {
                already = format_id(*live, audio) == requested.choice.id;
                free_media(*live);
                CoTaskMemFree(live);
            }
            if (!already) {
                auto hr = config->SetFormat(type);
                if (FAILED(hr)) return hr_message("SetFormat rejected " + requested.choice.label, hr);
            }
        }
        if (audio) {
            AudioFormat pcm;
            ComPtr<IAMBufferNegotiation> negotiation;
            if (parse_audio(*type, pcm) && SUCCEEDED(pin->QueryInterface(IID_PPV_ARGS(&negotiation)))) {
                const auto samples_per_buffer = std::max(1u, pcm.rate / 50);
                ALLOCATOR_PROPERTIES properties{-1, static_cast<LONG>(samples_per_buffer * pcm.align), -1, -1};
                negotiation->SuggestAllocatorProperties(&properties);
            }
        }
        ComPtr<Sink> sink;
        sink.Attach(new Sink(*type, audio, receive));
        auto hr = target->AddFilter(sink.Get(), audio ? L"Libretro audio" : L"Libretro video");
        if (FAILED(hr)) return hr_message("Cannot add capture sink", hr);
        hr = target->ConnectDirect(pin, sink->input(), type);
        if (FAILED(hr)) {
            target->RemoveFilter(sink.Get());
            return hr_message("ConnectDirect failed", hr);
        }
        if (!parse(sink->media(), actual) || format_id(sink->media(), audio) != requested.choice.id) {
            auto message = "Requested " + requested.choice.label + "; negotiated " + format_label(sink->media(), audio);
            target->Disconnect(pin);
            target->Disconnect(sink->input());
            target->RemoveFilter(sink.Get());
            return message;
        }
        if (audio) {
            audio_output = pin;
            audio_sink = sink;
        }
        return {};
    }

    void close_audio() {
        if (audio_control) audio_control->Stop();
        auto* target = audio_graph ? audio_graph.Get() : graph.Get();
        if (target && audio_sink) {
            target->Disconnect(audio_output.Get());
            target->Disconnect(audio_sink->input());
            target->RemoveFilter(audio_sink.Get());
        }
        audio_output.Reset();
        audio_sink.Reset();
        audio_events.Reset();
        audio_control.Reset();
        audio_graph.Reset();
    }
};

Graph::Graph(Receiver receiver) : impl_(new Impl(std::move(receiver))) {}
Graph::~Graph() { close(); delete impl_; }
void Graph::close() {
    auto& state = *impl_;
    if (state.control) state.control->Stop();
    state.close_audio();
    // Disconnect both sides of each connection before dropping filter references.
    ComPtr<IEnumFilters> enumerator;
    if (state.graph && SUCCEEDED(state.graph->EnumFilters(&enumerator))) {
        ComPtr<IBaseFilter> filter;
        while (enumerator->Next(1, filter.ReleaseAndGetAddressOf(), nullptr) == S_OK) {
            state.graph->RemoveFilter(filter.Get());
            enumerator->Reset();
            ComPtr<IBaseFilter> first;
            if (enumerator->Next(1, &first, nullptr) != S_OK) break;
            if (first == filter) break;
            enumerator->Reset();
        }
    }
    state.events.Reset();
    state.control.Reset();
    state.builder.Reset();
    state.graph.Reset();
}
static std::string stream_error(IMediaEvent* events) {
    if (!events) return {};
    long event{};
    LONG_PTR a{}, b{};
    while (events->GetEvent(&event, &a, &b, 0) == S_OK) {
        events->FreeEventParams(event, a, b);
        if (event == EC_ERRORABORT || event == EC_STREAM_ERROR_STOPPED)
            return hr_message("DirectShow stream error", static_cast<HRESULT>(a));
        if (event == EC_DEVICE_LOST && b == 0) return "DirectShow device disconnected";
    }
    return {};
}

std::string Graph::error() { return stream_error(impl_->events.Get()); }
std::string Graph::audio_error() {
    auto error = stream_error(impl_->audio_events.Get());
    if (!error.empty()) impl_->close_audio();
    return error;
}

Result Graph::open(const Request& request) {
    close();
    auto& state = *impl_;
    Result result;
    auto& catalog = result.catalog;
    auto videos = devices(CLSID_VideoInputDeviceCategory);
    auto audios = devices(CLSID_AudioInputDeviceCategory);
    for (const auto& item : videos) catalog.video_devices.push_back(item.choice);
    for (const auto& item : audios) catalog.audio_devices.push_back(item.choice);

    const Device* video = find_choice(videos, request.video);
    if (!video && request.video == "default" && !videos.empty()) video = &videos.front();
    if (!video) {
        result.error = request.video == "default" ? "No DirectShow capture device found" : "Selected video device is unavailable";
        return result;
    }
    catalog.selected_video = video->choice.id;
    auto hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&state.graph));
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER,
                                            IID_PPV_ARGS(&state.builder));
    if (SUCCEEDED(hr)) hr = state.builder->SetFiltergraph(state.graph.Get());
    ComPtr<IBaseFilter> video_filter;
    if (SUCCEEDED(hr)) hr = state.add(*video, video_filter, L"Video capture", state.graph.Get());
    if (FAILED(hr)) {
        result.error = hr_message("Cannot open " + video->choice.label, hr);
        return result;
    }

    ComPtr<IAMCrossbar> video_crossbar;
    ComPtr<IAMAnalogVideoDecoder> decoder;
    state.builder->FindInterface(&LOOK_UPSTREAM_ONLY, nullptr, video_filter.Get(), IID_PPV_ARGS(&video_crossbar));
    if (FAILED(video_filter.As(&decoder)))
        state.builder->FindInterface(&LOOK_UPSTREAM_ONLY, nullptr, video_filter.Get(), IID_PPV_ARGS(&decoder));

    auto video_pins = outputs(video_filter.Get(), MEDIATYPE_Video);
    auto inputs = routes(video_pins, video_crossbar.Get(), false);
    for (const auto& item : inputs) catalog.video_inputs.push_back(item.choice);
    auto input = find_choice(inputs, request.input);
    if (!input && request.input == "default" && !inputs.empty()) {
        input = &inputs.front();
        if (video_crossbar) {
            for (const auto& item : inputs) {
                long current{-1};
                if (item.cross_output >= 0 &&
                    SUCCEEDED(video_crossbar->get_IsRoutedTo(item.cross_output, &current)) &&
                    current == item.cross_input) { input = &item; break; }
            }
        }
    }
    if (!input) { result.error = "Selected video input unavailable"; return result; }
    catalog.selected_input = input->choice.id;
    catalog.analog = decoder || (input->cross_input >= 0 &&
                     input->choice.label.find("digital") == std::string::npos);
    if (FAILED(hr = apply_route(*input, video_crossbar.Get()))) {
        result.error = hr_message("Video input route failed", hr);
        return result;
    }
    if (decoder) {
        long supported{}, current{};
        decoder->get_TVFormat(&current);
        if (SUCCEEDED(decoder->get_AvailableTVFormats(&supported))) {
            for (auto& standard : standards)
                if (supported & standard.flag)
                    catalog.standards.push_back({std::to_string(standard.flag), standard.name});
            if (request.standard != "default") {
                auto it = std::find_if(catalog.standards.begin(), catalog.standards.end(),
                    [&](const auto& item) { return item.id == request.standard; });
                if (it == catalog.standards.end()) { result.error = "Selected TV standard unavailable"; return result; }
                const auto requested = std::stol(it->id);
                hr = decoder->put_TVFormat(requested);
                if (SUCCEEDED(hr)) hr = decoder->get_TVFormat(&current);
                if (FAILED(hr) || current != requested) {
                    result.error = hr_message("TV standard did not apply", FAILED(hr) ? hr : E_FAIL);
                    return result;
                }
            }
            catalog.selected_standard = std::to_string(current);
        }
    }

    auto available_video = formats(input->output->pin.Get(), false);
    for (const auto& item : available_video) catalog.video_formats.push_back(item.choice);
    auto video_format = find_choice(available_video, request.video_format);
    if (!video_format && request.video_format == "default" && !available_video.empty())
        video_format = &available_video.front();
    if (!video_format) { result.error = "No matching supported video format"; return result; }
    catalog.selected_video_format = video_format->choice.id;
    result.error = state.connect(input->output->pin.Get(), *video_format, false, result.video,
                                 parse_video, state.graph.Get());
    if (!result.error.empty()) return result;

    if (request.audio_mode != "disabled") {
        auto audio_filter = video_filter;
        auto audio_pins = outputs(audio_filter.Get(), MEDIATYPE_Audio);
        const Device* selected_audio{};
        if (request.audio_mode == "external") {
            selected_audio = find_choice(audios, request.audio);
            if (!selected_audio && request.audio == "default" && !audios.empty()) selected_audio = &audios.front();
        } else if (audio_pins.empty()) {
            auto usb = usb_product(video->identity);
            for (const auto& candidate : audios) {
                const bool same_container = video->container != GUID_NULL &&
                    candidate.container == video->container;
                const bool same_product = !usb.empty() && usb_product(candidate.identity) == usb;
                if (!same_container && !same_product) continue;
                if (selected_audio) { selected_audio = nullptr; break; }
                selected_audio = &candidate;
            }
            if (request.audio != "default") selected_audio = find_choice(audios, request.audio);
        }
        if (selected_audio) {
            catalog.selected_audio = selected_audio->choice.id;
            audio_filter.Reset();
            hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&state.audio_graph));
            if (SUCCEEDED(hr)) hr = state.add(*selected_audio, audio_filter, L"Audio capture", state.audio_graph.Get());
            audio_pins = SUCCEEDED(hr) ? outputs(audio_filter.Get(), MEDIATYPE_Audio) : std::vector<Output>{};
            if (FAILED(hr)) result.audio_error = hr_message("Cannot open selected audio device", hr);
        } else if (request.audio_mode == "external") {
            audio_pins.clear();
        }
        ComPtr<IAMCrossbar> audio_crossbar;
        if (!selected_audio) audio_crossbar = video_crossbar;
        else if (audio_filter && state.audio_graph) {
            ComPtr<ICaptureGraphBuilder2> audio_builder;
            if (SUCCEEDED(CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(&audio_builder))) && SUCCEEDED(audio_builder->SetFiltergraph(state.audio_graph.Get())))
                audio_builder->FindInterface(&LOOK_UPSTREAM_ONLY, nullptr, audio_filter.Get(), IID_PPV_ARGS(&audio_crossbar));
        }
        auto audio_routes = routes(audio_pins, audio_crossbar.Get(), true);
        for (const auto& item : audio_routes) catalog.audio_inputs.push_back(item.choice);
        auto audio_input = find_choice(audio_routes, request.audio_input);
        if (!audio_input && request.audio_input == "default" && !audio_routes.empty()) {
            audio_input = &audio_routes.front();
            if (input->related >= 0 && !selected_audio)
                for (const auto& route : audio_routes)
                    if (route.cross_input == input->related) { audio_input = &route; break; }
        }
        if (audio_input) {
            catalog.selected_audio_input = audio_input->choice.id;
            if (FAILED(hr = apply_route(*audio_input, audio_crossbar.Get())))
                result.audio_error = hr_message("Audio input route failed", hr);
            auto available_audio = formats(audio_input->output->pin.Get(), true);
            for (const auto& item : available_audio) catalog.audio_formats.push_back(item.choice);
            auto audio_format = find_choice(available_audio, request.audio_format);
            if (!audio_format && request.audio_format == "default" && !available_audio.empty())
                audio_format = &available_audio.front();
            if (result.audio_error.empty() && audio_format) {
                catalog.selected_audio_format = audio_format->choice.id;
                result.audio_error = state.connect(audio_input->output->pin.Get(), *audio_format, true,
                    result.audio, parse_audio, state.audio_graph ? state.audio_graph.Get() : state.graph.Get());
            } else if (result.audio_error.empty()) result.audio_error = "No matching PCM format";
        } else if (result.audio_error.empty()) {
            result.audio_error = "Selected audio input unavailable; video continues";
        }
    }

    hr = state.graph.As(&state.control);
    if (SUCCEEDED(hr)) state.graph.As(&state.events);
    if (SUCCEEDED(hr)) hr = state.control->Run();
    if (FAILED(hr) && state.control && state.audio_sink && !state.audio_graph) {
        result.audio_error = hr_message("Integrated audio prevented graph startup; audio muted", hr);
        state.control->Stop();
        state.close_audio();
        result.audio = {};
        hr = state.control->Run();
    }
    if (SUCCEEDED(hr) && state.audio_graph && state.audio_sink) {
        auto audio_hr = state.audio_graph.As(&state.audio_control);
        if (SUCCEEDED(audio_hr)) state.audio_graph.As(&state.audio_events);
        if (SUCCEEDED(audio_hr)) audio_hr = state.audio_control->Run();
        if (FAILED(audio_hr)) {
            result.audio_error = hr_message("Audio graph failed to start; audio muted, negotiated " +
                std::to_string(result.audio.rate) + " Hz, " + std::to_string(result.audio.bits) +
                "-bit, channels=" + std::to_string(result.audio.channels), audio_hr);
            state.close_audio();
            result.audio = {};
        }
    }
    if (FAILED(hr)) result.error = hr_message("Cannot run DirectShow graph", hr);
    result.running = SUCCEEDED(hr);
    return result;
}
} // namespace capture
