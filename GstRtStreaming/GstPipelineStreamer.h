#pragma once

#include "GstWebRTCPeer.h"


class GstPipelineStreamer : public GstWebRTCPeer
{
public:
    GstPipelineStreamer(const std::string& pipeline);

protected:
    void prepare(const WebRTCConfigPtr&) noexcept override;

private:
    const std::string _pipeline;
};
