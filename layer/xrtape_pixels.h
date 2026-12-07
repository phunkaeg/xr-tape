#pragma once

#include <cstdint>
#include <string>

namespace pixels {
struct Image {
    const char* status = "unavailable";
    std::string file;
    int64_t format = 0;
    uint32_t index = 0;
    bool srgb = false;
};

void start(unsigned frameCount);
bool enabled();
void session_created(XrSession session, bool d3d11);
void session_destroyed(XrSession session);
void swapchain_created(XrSession session, XrSwapchain swapchain, const XrSwapchainCreateInfo& info);
void swapchain_destroyed(XrSwapchain swapchain);
void enumerated(XrSwapchain swapchain, uint32_t count, const XrSwapchainImageBaseHeader* images);
void acquired(XrSwapchain swapchain, uint32_t index);
void waited(XrSwapchain swapchain);
void copy_before_release(XrSwapchain swapchain);
void released(XrSwapchain swapchain, bool success);
void finish_frame();
Image save(const XrSwapchainSubImage& sub, const std::string& trace, uint64_t frame, unsigned eye);
}
