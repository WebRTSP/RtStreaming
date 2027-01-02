#include "GstCameraStreamer.h"

#include <algorithm>
#include <array>

#include <glib.h>
#include <gst/gst.h>
#include <gst/video/videooverlay.h>

#include <CxxPtr/GlibPtr.h>
#include <CxxPtr/GstPtr.h>

#include "Log.h"


static const auto Log = GstRtStreamingLog;

namespace
{
    inline constexpr std::array PreferredRawCaps =
    {
        "video/x-raw, width=800, height=600, framerate=[10/1, 30/1]",
        "video/x-raw, width=640, height=480, framerate=[10/1, 30/1]",
    };

    inline constexpr std::array PreferredMjpegCaps =
    {
        "image/jpeg, width=1280, height=720, framerate=[15/1, 30/1]",
        "image/jpeg, width=1920, height=1080, framerate=[15/1, 30/1]",
        "image/jpeg, width=800, height=600, framerate=[15/1, 30/1]",
        "image/jpeg, width=640, height=480, framerate=[15/1, 30/1]",
    };
}

std::vector<GstDevicePtr> GstCameraStreamer::GetVideoDevices(bool all) noexcept
{
    g_autoptr(GstDeviceMonitor) monitor = gst_device_monitor_new();

    if(all)
        gst_device_monitor_set_show_all_devices(monitor, true);

    g_autoptr(GstCaps) caps = gst_caps_from_string("video/x-raw; image/jpeg");
    gst_device_monitor_add_filter(monitor, "Video/Source", caps);

    std::vector<GstDevicePtr> outDevices;
    g_autolist(GstDevice) devices = gst_device_monitor_get_devices(monitor);
    g_list_foreach(
        devices,
        + [] (gpointer devicePtr, gpointer userData) {
            GstDevice* device = static_cast<GstDevice*>(devicePtr);
            std::vector<GstDevicePtr>& outDevices =
                *static_cast<std::vector<GstDevicePtr>*>(userData);
            outDevices.emplace_back(GST_DEVICE(gst_object_ref(device)));
        },
        &outDevices);

    return outDevices;
}

GstDevicePtr GstCameraStreamer::GetPreferredVideoDevice() noexcept
{
    std::vector<GstDevicePtr> videoDevices = GetVideoDevices(false);
    if(videoDevices.empty()) {
        Log()->debug("Filtered device list is empty. Requesting all available devices");
        videoDevices = GetVideoDevices(true);
    }

    if(videoDevices.empty()) {
        Log()->info("No input video device found");
        return nullptr;
    }

    std::stable_partition(
        videoDevices.begin(),
        videoDevices.end(),
        [] (const GstDevicePtr& devicePtr) -> bool {
            GstDevice* device = devicePtr.get();
            GstStructurePtr properties(gst_device_get_properties(device));
            gboolean isDefault;
            if(gst_structure_get_boolean(properties.get(), "is-default", &isDefault))
                return isDefault;

            return false;
        });

    return std::move(videoDevices.front());
}

GstCameraStreamer::GstCameraStreamer(
    const std::optional<VideoResolution>& resolution,
    const std::optional<unsigned>& framerate,
    const std::optional<std::string>& h264Level,
    bool useHwEncoder) :
    _resolution(resolution),
    _framerate(framerate),
    _h264Level(h264Level),
    _useHwEncoder(useHwEncoder)
{
}

bool GstCameraStreamer::isMjpegSupported(GstCaps* deviceCaps) const noexcept
{
    GstCapsPtr mjpegCaps(gst_caps_from_string("image/jpeg"));
    return gst_caps_can_intersect(mjpegCaps.get(), deviceCaps);
}

bool GstCameraStreamer::isRawPreferable(GstCaps* deviceCaps) const noexcept
{
    if(!_resolution.has_value() || !_framerate.has_value())
        return !isMjpegSupported(deviceCaps); // prefer mjpeg by default

    GstCapsPtr rawCaps(
        gst_caps_from_string(
            std::format(
                "video/x-raw, width={}, height={}, framerate={}/1",
                _resolution->width,
                _resolution->height,
                _framerate.value()).c_str()));

    return gst_caps_can_intersect(rawCaps.get(), deviceCaps);
}

bool GstCameraStreamer::isMjpegPreferable(GstCaps* deviceCaps) const noexcept
{
    if(!_resolution.has_value() || !_framerate.has_value())
        return isMjpegSupported(deviceCaps); // prefer mjpeg by default

    GstCapsPtr mjpegCaps(
        gst_caps_from_string(
            std::format(
                "image/jpeg, width={}, height={}, framerate={}/1",
                _resolution->width,
                _resolution->height,
                _framerate.value()).c_str()));

    return gst_caps_can_intersect(mjpegCaps.get(), deviceCaps);
}

bool GstCameraStreamer::filterCaps(
    GstDevice* device,
    GstBin* pipeline,
    bool mjpegIn,
    std::string_view defaultH264Level) noexcept
{
    GstElementPtr cameraFilterPtr(gst_bin_get_by_name(pipeline, "cameraFilter"));
    GstElementPtr encoderFilterPtr(gst_bin_get_by_name(pipeline, "encoderFilter"));
    if(!cameraFilterPtr || !encoderFilterPtr)
        return false;

    std::string cameraCaps;
    if(_resolution.has_value() || _framerate.has_value()) {
        cameraCaps = mjpegIn ?
            "image/jpeg" :
            "video/x-raw,interlace-mode=progressive";
        if(_resolution.has_value()) {
            cameraCaps += std::format(
                ",width={},height={}",
                _resolution->width,
                _resolution->height);
        }
        if(_framerate.has_value())
            cameraCaps += std::format(",framerate={}/1", _framerate.value());
    } else {
        GstCapsPtr deviceCaps(gst_device_get_caps(device));
        if(mjpegIn) {
            for(const char* preferredCaps: PreferredMjpegCaps) {
                GstCapsPtr gstCaps(gst_caps_from_string(preferredCaps));
                if(gst_caps_can_intersect(deviceCaps.get(), gstCaps.get())) {
                    cameraCaps = preferredCaps;
                    break;
                }
            }
        } else {
            for(const char* preferredCaps: PreferredRawCaps) {
                GstCapsPtr gstCaps(gst_caps_from_string(preferredCaps));
                if(gst_caps_can_intersect(deviceCaps.get(), gstCaps.get())) {
                    cameraCaps = preferredCaps;
                    break;
                }
            }
        }
    }
    Log()->debug("Selected camera caps: {}", cameraCaps);
    gst_util_set_object_arg(G_OBJECT(cameraFilterPtr.get()), "caps", cameraCaps.c_str());

    std::string encodeCaps =
        "video/x-h264,"
        "profile=constrained-baseline";
    if(_h264Level.has_value())
        encodeCaps += std::format(",level={}", _h264Level.value());
    else if(!defaultH264Level.empty())
        encodeCaps += std::format(",level={}", defaultH264Level);
    gst_util_set_object_arg(G_OBJECT(encoderFilterPtr.get()), "caps", encodeCaps.c_str());

    return true;
}

bool GstCameraStreamer::preparePipeline(GstDevice* device, bool useMjpeg) noexcept
{
    std::string pipelineDesc = "capsfilter name=cameraFilter ! ";

    if(useMjpeg)
        pipelineDesc += "jpegdec ! ";

    pipelineDesc += " tee name=previewTee ! queue ! valve name=streamingValve drop=true ! ";

    std::string_view defaultH264Level;
    GstElementFactoryPtr factoryPtr = MakeGstPtr(gst_element_factory_find("v4l2h264enc"));
    if(_useHwEncoder && factoryPtr) {
        pipelineDesc += "v4l2h264enc ! ";
        defaultH264Level = "(string)4"; // v4l2h264enc needs explicit level
    } else
        pipelineDesc += "x264enc tune=zerolatency speed-preset=ultrafast ! ";

    pipelineDesc +=
        "queue ! "
        "capsfilter name=encoderFilter ! "
        "rtph264pay pt=99 config-interval=-1 ! tee name=tee";

    pipelineDesc +=
        "\npreviewTee. ! queue ! valve name=previewValve drop=true ! "
        "videoconvert ! appsink name=appSink async=false leaky-type=downstream";

    GError* parseError = nullptr;
    GstElementPtr pipelinePtr(gst_parse_launch(pipelineDesc.c_str(), &parseError));
    GErrorPtr parseErrorPtr(parseError);
    if(parseError) {
        Log()->error("Failed to parse pipeline: {}", parseError->message);
        return false;
    }

    GstBin* pipeline = GST_BIN(pipelinePtr.get());

    GstElementPtr cameraFilterPtr(gst_bin_get_by_name(pipeline, "cameraFilter"));
    if(!cameraFilterPtr)
        return false;

    GstElementPtr source = MakeGstPtr(gst_device_create_element(device, nullptr));
    if(!source) {
        Log()->error("Failed to create video source element");
        return false;
    }
    if(!gst_bin_add(GST_BIN(pipeline), source.get()))
        return false;
    if(!gst_element_link(source.get(), cameraFilterPtr.get()))
        return false;

    if(!filterCaps(device, pipeline, useMjpeg, defaultH264Level))
        return false;

    GstElementPtr teePtr(gst_bin_get_by_name(GST_BIN(pipeline), "tee"));
    if(!teePtr)
        return false;

    setPipeline(std::move(pipelinePtr));
    setTee(teePtr.get());

    play();

    return true;
}

bool GstCameraStreamer::preparePipeline() noexcept
{
    if(pipeline())
        return true; // already prepared

    GstDevicePtr preferredDevice = GetPreferredVideoDevice();
    if(!preferredDevice)
        return false; // FIXME! it's required to notify about missing webcams

    GstCapsPtr deviceCaps(gst_device_get_caps(preferredDevice.get()));
    if(isMjpegPreferable(deviceCaps.get()))
        return preparePipeline(preferredDevice.get(), true);
    else if(isRawPreferable(deviceCaps.get()))
        return preparePipeline(preferredDevice.get(), false);
    else {
        Log()->info("The preferred video device can be used neither as a RAW source nor as an MJPEG source");
        return false;
    }
}

bool GstCameraStreamer::prepare() noexcept
{
    if(_streamingActivated)
        return true;

    if(!preparePipeline())
        return false;

    GstElementPtr streamingValvePtr(gst_bin_get_by_name(GST_BIN(pipeline()), "streamingValve"));
    if(!streamingValvePtr)
        return false;

    g_object_set(streamingValvePtr.get(), "drop", FALSE, nullptr);

    _streamingActivated = true;

    return true;
}

void GstCameraStreamer::maybeCleanup() noexcept
{
    if(!pipeline()) {
        assert(!_previewActivated && !_streamingActivated);
        return;
    }

    if(!_streamingActivated && !_previewActivated)
        GstStreamingSource::cleanup();
}

void GstCameraStreamer::cleanup() noexcept
{
    if(!pipeline()) {
        assert(!_previewActivated && !_streamingActivated);
        return;
    }

    GstElementPtr streamingValvePtr(gst_bin_get_by_name(GST_BIN(pipeline()), "streamingValve"));
    assert(streamingValvePtr);
    if(streamingValvePtr)
        g_object_set(streamingValvePtr.get(), "drop", TRUE, nullptr);

    _streamingActivated = false;

    maybeCleanup();
}

bool GstCameraStreamer::activatePreview(
    std::shared_ptr<RenderDelegate>&& renderDelegate) noexcept
{
    if(!renderDelegate)
        return false;

    assert(!_previewActivated);
    if(_previewActivated)
        return false;

    if(!preparePipeline())
        return false;

    GstElementPtr appSinkPtr(gst_bin_get_by_name(GST_BIN(pipeline()), "appSink"));
    if(!appSinkPtr || !GST_APP_SINK(appSinkPtr.get()))
        return false;

    GstElementPtr previewValvePtr(gst_bin_get_by_name(GST_BIN(pipeline()), "previewValve"));
    if(!previewValvePtr)
        return false;

    struct CallbackContext
    {
        std::shared_ptr<RenderDelegate> renderDelegate;
    };
    GstAppSinkSimpleCallbacksPtr callbacksPtr(gst_app_sink_simple_callbacks_new());
    gst_app_sink_simple_callbacks_set_new_sample(
        callbacksPtr.get(),
        + [] (GstAppSink* appSink, gpointer userData) -> GstFlowReturn {
            CallbackContext& context = *static_cast<CallbackContext*>(userData);
            while(GstSample* sample = gst_app_sink_try_pull_sample(appSink, 0)) {
                GstCaps* caps = gst_sample_get_caps(sample);
                GstBuffer* buffer = gst_sample_get_buffer(sample);
                context.renderDelegate->render(caps, buffer);
                gst_sample_unref(sample);
            }
            return GST_FLOW_OK;
        },
        new CallbackContext { std::move(renderDelegate) },
        [] (gpointer userData) { delete static_cast<CallbackContext*>(userData); });
    gst_app_sink_set_simple_callbacks(GST_APP_SINK(appSinkPtr.get()), callbacksPtr.release());
    _previewActivated = true;

    g_object_set(previewValvePtr.get(), "drop", FALSE, nullptr);

    return true;
}

void GstCameraStreamer::deactivatePreview() noexcept
{
    if(!pipeline()) {
        assert(!_previewActivated && !_streamingActivated);
        return;
    }

    GstElementPtr previewValvePtr(gst_bin_get_by_name(GST_BIN(pipeline()), "previewValve"));
    assert(previewValvePtr);
    if(previewValvePtr)
        g_object_set(previewValvePtr.get(), "drop", TRUE, nullptr);

    GstElementPtr appSinkPtr(gst_bin_get_by_name(GST_BIN(pipeline()), "appSink"));
    assert(appSinkPtr && GST_APP_SINK(appSinkPtr.get()));
    if(appSinkPtr && GST_APP_SINK(appSinkPtr.get()))
        gst_app_sink_set_simple_callbacks(GST_APP_SINK(appSinkPtr.get()), nullptr);

    _previewActivated = false;

    maybeCleanup();
}
