#include "GstCameraStreamer.h"

#include <algorithm>

#include <glib.h>
#include <gst/gst.h>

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

bool GstCameraStreamer::prepare(GstDevice* device, bool useMjpeg) noexcept
{
    std::string transcodePipeline = "capsfilter name=cameraFilter ! ";

    if(useMjpeg)
        transcodePipeline += "jpegdec ! queue ! ";

    std::string_view defaultH264Level;
    GstElementFactoryPtr factoryPtr = MakeGstPtr(gst_element_factory_find("v4l2h264enc"));
    if(_useHwEncoder && factoryPtr) {
        transcodePipeline += "v4l2h264enc ! ";
        defaultH264Level = "(string)4"; // v4l2h264enc needs explicit level
    } else
        transcodePipeline += "x264enc tune=zerolatency speed-preset=ultrafast ! ";

    transcodePipeline +=
        "queue ! "
        "capsfilter name=encoderFilter ! "
        "rtph264pay pt=99 config-interval=-1 ! tee name=tee";

    GError* parseError = nullptr;
    GstElementPtr pipelinePtr(gst_parse_launch(transcodePipeline.c_str(), &parseError));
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

    return true;
}

bool GstCameraStreamer::prepare() noexcept
{
    if(pipeline())
        return true; // already prepared

    GstDevicePtr preferredDevice = GetPreferredVideoDevice();
    if(!preferredDevice)
        return false;

    GstCapsPtr deviceCaps(gst_device_get_caps(preferredDevice.get()));
    if(isMjpegPreferable(deviceCaps.get()))
        return prepare(preferredDevice.get(), true);
    else if(isRawPreferable(deviceCaps.get()))
        return prepare(preferredDevice.get(), false);
    else {
        Log()->info("The preferred video device can be used neither as a RAW source nor as an MJPEG source");
        return false;
    }
}
