#include "loopbackaudio.h"

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <ksmedia.h>
#include <propsys.h>
#include <propvarutil.h>

#include <cmath>
#include <cstring>
#include <cstdio>

static const GUID kClsidMMDeviceEnumerator =
    {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID kIidMMDeviceEnumerator =
    {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID kIidAudioClient =
    {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
static const GUID kIidAudioCaptureClient =
    {0xC8ADBD64, 0xE71E, 0x48A0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};
static const GUID kSubtypeIeeeFloat =
    {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};

static const PROPERTYKEY kPkeyFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

static QString friendlyName(IMMDevice *device)
{
    if (!device)
        return QString();
    IPropertyStore *props = nullptr;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &props)) || !props)
        return QString();
    PROPVARIANT var;
    PropVariantInit(&var);
    QString name;
    if (SUCCEEDED(props->GetValue(kPkeyFriendlyName, &var)) && var.vt == VT_LPWSTR)
        name = QString::fromWCharArray(var.pwszVal);
    PropVariantClear(&var);
    props->Release();
    return name;
}

QStringList LoopbackAudio::listRenderDevices()
{
    QStringList out;
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool com = SUCCEEDED(hr);

    IMMDeviceEnumerator *enumerator = nullptr;
    if (SUCCEEDED(CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                   kIidMMDeviceEnumerator, (void **)&enumerator))
        && enumerator) {
        IMMDeviceCollection *col = nullptr;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col))
            && col) {
            UINT count = 0;
            col->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice *d = nullptr;
                if (SUCCEEDED(col->Item(i, &d)) && d) {
                    const QString n = friendlyName(d);
                    if (!n.isEmpty())
                        out << n;
                    d->Release();
                }
            }
            col->Release();
        }
        enumerator->Release();
    }
    if (com)
        CoUninitialize();
    return out;
}

LoopbackAudio::LoopbackAudio(QObject *parent)
    : QObject(parent)
{
    m_timer.setInterval(20);
    connect(&m_timer, &QTimer::timeout, this, &LoopbackAudio::poll);
}

LoopbackAudio::~LoopbackAudio()
{
    stop();
}

bool LoopbackAudio::start(const QString &deviceName)
{
    if (m_running)
        return true;

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(hr))
        m_comInit = true;
    else if (hr != RPC_E_CHANGED_MODE) {
        emit errorOccurred(QStringLiteral("COM 初始化失败"));
        return false;
    }

    auto releaseAll = [this]() {
        m_timer.stop();
        if (m_client)
            static_cast<IAudioClient *>(m_client)->Stop();
        if (m_capture) {
            static_cast<IAudioCaptureClient *>(m_capture)->Release();
            m_capture = nullptr;
        }
        if (m_client) {
            static_cast<IAudioClient *>(m_client)->Release();
            m_client = nullptr;
        }
        if (m_device) {
            static_cast<IMMDevice *>(m_device)->Release();
            m_device = nullptr;
        }
        if (m_enumerator) {
            static_cast<IMMDeviceEnumerator *>(m_enumerator)->Release();
            m_enumerator = nullptr;
        }
        if (m_format) {
            CoTaskMemFree(m_format);
            m_format = nullptr;
        }
        if (m_comInit) {
            CoUninitialize();
            m_comInit = false;
        }
        m_running = false;
    };

    auto fail = [&](const QString &msg) -> bool {
        emit errorOccurred(msg);
        releaseAll();
        return false;
    };

    IMMDeviceEnumerator *enumerator = nullptr;
    hr = CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                          kIidMMDeviceEnumerator, (void **)&enumerator);
    if (FAILED(hr) || !enumerator)
        return fail(QStringLiteral("无法创建设备枚举器"));
    m_enumerator = enumerator;

    IMMDevice *device = nullptr;

    if (!deviceName.isEmpty()) {
        IMMDeviceCollection *col = nullptr;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col))
            && col) {
            UINT count = 0;
            col->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice *d = nullptr;
                if (SUCCEEDED(col->Item(i, &d)) && d) {
                    if (friendlyName(d).contains(deviceName, Qt::CaseInsensitive)) {
                        device = d;
                        break;
                    }
                    d->Release();
                }
            }
            col->Release();
        }
    }

    if (!device) {
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eCommunications, &device);
        if (FAILED(hr) || !device)
            hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    }

    if (FAILED(hr) || !device)
        return fail(QStringLiteral("无法获取默认播放设备"));

    std::printf("Loopback device: %s\n", friendlyName(device).toUtf8().constData());
    m_device = device;

    IAudioClient *client = nullptr;
    hr = device->Activate(kIidAudioClient, CLSCTX_ALL, nullptr, (void **)&client);
    if (FAILED(hr) || !client)
        return fail(QStringLiteral("无法创建音频客户端"));
    m_client = client;

    WAVEFORMATEX *fmt = nullptr;
    hr = client->GetMixFormat(&fmt);
    if (FAILED(hr) || !fmt)
        return fail(QStringLiteral("无法获取混音格式"));
    m_format = fmt;

    m_sampleRate = static_cast<int>(fmt->nSamplesPerSec);
    m_channels = static_cast<int>(fmt->nChannels);
    m_bits = static_cast<int>(fmt->wBitsPerSample);
    m_isFloat = (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
    if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        const WAVEFORMATEXTENSIBLE *ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(fmt);
        m_isFloat = IsEqualGUID(ext->SubFormat, kSubtypeIeeeFloat);
    }
    std::printf("Loopback format: %d Hz, %d ch, %d bits, float=%d\n",
                m_sampleRate, m_channels, m_bits, m_isFloat ? 1 : 0);

    const REFERENCE_TIME duration = 1000000; // 100ms
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK,
                            duration, 0, fmt, nullptr);
    if (FAILED(hr))
        return fail(QStringLiteral("Loopback 初始化失败"));

    IAudioCaptureClient *capture = nullptr;
    hr = client->GetService(kIidAudioCaptureClient, (void **)&capture);
    if (FAILED(hr) || !capture)
        return fail(QStringLiteral("无法获取采集客户端"));
    m_capture = capture;

    hr = client->Start();
    if (FAILED(hr))
        return fail(QStringLiteral("Loopback 启动失败"));

    m_mono.clear();
    m_resamplePos = 0.0;
    m_running = true;
    m_timer.start();
    return true;
}

void LoopbackAudio::stop()
{
    m_timer.stop();
    if (m_client)
        static_cast<IAudioClient *>(m_client)->Stop();
    if (m_capture) {
        static_cast<IAudioCaptureClient *>(m_capture)->Release();
        m_capture = nullptr;
    }
    if (m_client) {
        static_cast<IAudioClient *>(m_client)->Release();
        m_client = nullptr;
    }
    if (m_device) {
        static_cast<IMMDevice *>(m_device)->Release();
        m_device = nullptr;
    }
    if (m_enumerator) {
        static_cast<IMMDeviceEnumerator *>(m_enumerator)->Release();
        m_enumerator = nullptr;
    }
    if (m_format) {
        CoTaskMemFree(m_format);
        m_format = nullptr;
    }
    if (m_comInit) {
        CoUninitialize();
        m_comInit = false;
    }
    m_running = false;
}

void LoopbackAudio::poll()
{
    if (!m_capture || !m_running)
        return;

    IAudioCaptureClient *cap = static_cast<IAudioCaptureClient *>(m_capture);
    UINT32 packet = 0;

    while (cap->GetNextPacketSize(&packet) == S_OK && packet > 0) {
        BYTE *data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        const HRESULT hr = cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
        if (FAILED(hr))
            break;

        if (frames > 0) {
            if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                for (UINT32 i = 0; i < frames; ++i)
                    m_mono.append(0.0f);
            } else {
                const int bytesPerSample = m_bits / 8;
                const int frameBytes = bytesPerSample * m_channels;
                for (UINT32 i = 0; i < frames; ++i) {
                    const BYTE *p = data + i * frameBytes;
                    float sum = 0.0f;
                    for (int c = 0; c < m_channels; ++c) {
                        if (m_isFloat && bytesPerSample == 4) {
                            float v = 0.0f;
                            std::memcpy(&v, p + c * bytesPerSample, 4);
                            sum += v;
                        } else if (m_bits == 16) {
                            qint16 v = 0;
                            std::memcpy(&v, p + c * bytesPerSample, 2);
                            sum += static_cast<float>(v) / 32768.0f;
                        } else if (m_bits == 32) {
                            qint32 v = 0;
                            std::memcpy(&v, p + c * bytesPerSample, 4);
                            sum += static_cast<float>(v) / 2147483648.0f;
                        }
                    }
                    m_mono.append(sum / static_cast<float>(m_channels));
                }
            }
        }
        cap->ReleaseBuffer(frames);
    }

    if (m_mono.isEmpty())
        return;

    QByteArray out;
    auto pushSample = [&out](float f) {
        const float clamped = qBound(-1.0f, f, 1.0f);
        const qint16 v = static_cast<qint16>(std::lround(clamped * 32767.0f));
        out.append(reinterpret_cast<const char *>(&v), 2);
    };

    if (m_sampleRate == 16000) {
        for (float f : m_mono)
            pushSample(f);
        m_mono.clear();
    } else {
        const double ratio = static_cast<double>(m_sampleRate > 0 ? m_sampleRate : 48000) / 16000.0;
        while (m_resamplePos + 1.0 < static_cast<double>(m_mono.size())) {
            const int i0 = static_cast<int>(std::floor(m_resamplePos));
            const double frac = m_resamplePos - i0;
            const float s = m_mono[i0] * (1.0f - static_cast<float>(frac))
                            + m_mono[i0 + 1] * static_cast<float>(frac);
            pushSample(s);
            m_resamplePos += ratio;
        }
        const int drop = static_cast<int>(std::floor(m_resamplePos));
        if (drop > 0) {
            m_mono.remove(0, drop);
            m_resamplePos -= drop;
        }
    }

    if (!out.isEmpty())
        emit pcmReady(out);
}
