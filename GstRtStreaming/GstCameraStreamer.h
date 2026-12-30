#pragma once

#include "GstStreamingSource.h"


class GstCameraStreamer : public GstStreamingSource
{
public:
    struct VideoResolution {
        unsigned width;
        unsigned height;
    };

    static std::vector<GstDevicePtr> GetVideoDevices(bool all) noexcept;
    static GstDevicePtr GetPreferredVideoDevice() noexcept;

    GstCameraStreamer(
        const std::optional<VideoResolution>& resolution = std::optional<VideoResolution>(),
        const std::optional<unsigned>& framerate = std::optional<unsigned>(),
        const std::optional<std::string>& h264Level = std::optional<std::string>(),
        bool useHwEncoder = true);

    struct RenderDelegate
    {
        // implementation should be thread safe
        virtual void render(GstCaps*, GstBuffer*) noexcept = 0;
    };
    bool activatePreview(std::shared_ptr<RenderDelegate>&&) noexcept;
    void deactivatePreview() noexcept;

protected:
    bool prepare() noexcept override;
    void cleanup() noexcept override;
    void maybeCleanup() noexcept;

private:
    bool isMjpegSupported(GstCaps*) const noexcept;
    bool isRawPreferable(GstCaps*) const noexcept;
    bool isMjpegPreferable(GstCaps*) const noexcept;

    bool preparePipeline() noexcept;
    bool preparePipeline(GstDevice*, bool useMjpeg) noexcept;
    bool filterCaps(
        GstDevice*,
        GstBin* pipeline,
        bool mjpegIn,
        std::string_view defaultH264Level) noexcept;

private:
    const std::optional<VideoResolution> _resolution;
    const std::optional<unsigned> _framerate;
    const std::optional<std::string> _h264Level;
    const bool _useHwEncoder;

    bool _previewActivated = false;
    bool _streamingActivated = false;
};
