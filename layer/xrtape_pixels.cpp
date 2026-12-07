#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include "xrtape_pixels.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pixels {
namespace {
using Microsoft::WRL::ComPtr;
constexpr uint64_t kByteBudget = 128ull * 1024 * 1024;

struct Swapchain {
    XrSession session = XR_NULL_HANDLE;
    bool protectedContent = false;
    std::vector<ComPtr<ID3D11Texture2D>> images;
    std::deque<uint32_t> acquired;
    ComPtr<ID3D11Texture2D> staging;
    ComPtr<ID3D11DeviceContext> context;
    D3D11_TEXTURE2D_DESC desc{};
    uint64_t stagingBytes = 0;
    uint32_t stagedIndex = 0;
    const char* status = "no-released-image";
    bool flushed = false;
    bool waited = false;
};

std::atomic<unsigned> remaining{0};
std::mutex mutex;
std::unordered_set<XrSession> sessions;
std::unordered_map<XrSwapchain, Swapchain> chains;
uint64_t totalBytes = 0;

bool supported(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
           f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
}
}

void start(unsigned frameCount) {
    std::lock_guard<std::mutex> lock(mutex);
    chains.clear();
    sessions.clear();
    totalBytes = 0;
    remaining = frameCount;
}

bool enabled() { return remaining.load() != 0; }

void session_created(XrSession session, bool d3d11) {
    if (!d3d11 || !enabled()) return;
    std::lock_guard<std::mutex> lock(mutex);
    sessions.insert(session);
}

void session_destroyed(XrSession session) {
    std::lock_guard<std::mutex> lock(mutex);
    sessions.erase(session);
    for (auto it = chains.begin(); it != chains.end();) {
        if (it->second.session == session) {
            totalBytes -= it->second.stagingBytes;
            it = chains.erase(it);
        } else {
            ++it;
        }
    }
}

void swapchain_created(XrSession session, XrSwapchain handle, const XrSwapchainCreateInfo& info) {
    if (!enabled()) return;
    std::lock_guard<std::mutex> lock(mutex);
    if (!sessions.count(session)) return;
    auto& chain = chains[handle];
    chain.session = session;
    chain.protectedContent = (info.createFlags & XR_SWAPCHAIN_CREATE_PROTECTED_CONTENT_BIT) != 0;
}

void swapchain_destroyed(XrSwapchain handle) {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = chains.find(handle);
    if (it == chains.end()) return;
    totalBytes -= it->second.stagingBytes;
    chains.erase(it);
}

void enumerated(XrSwapchain handle, uint32_t count, const XrSwapchainImageBaseHeader* images) {
    if (!enabled() || !count || !images) return;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = chains.find(handle);
    if (it == chains.end() || it->second.protectedContent) return;
    auto& chain = it->second;
    const auto* native = reinterpret_cast<const XrSwapchainImageD3D11KHR*>(images);
    chain.images.clear();
    for (uint32_t i = 0; i < count; ++i) {
        if (native[i].type != XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR || !native[i].texture) {
            chain.images.clear();
            return;
        }
        chain.images.emplace_back(native[i].texture);
    }
}

void acquired(XrSwapchain handle, uint32_t index) {
    if (!enabled()) return;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = chains.find(handle);
    if (it != chains.end()) it->second.acquired.push_back(index);
}

void waited(XrSwapchain handle) {
    if (!enabled()) return;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = chains.find(handle);
    if (it != chains.end() && !it->second.acquired.empty()) it->second.waited = true;
}

void copy_before_release(XrSwapchain handle) {
    if (!enabled()) return;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = chains.find(handle);
    if (it == chains.end()) return;
    auto& chain = it->second;
    if (chain.protectedContent) { chain.status = "protected"; return; }
    if (!chain.waited || chain.acquired.empty()) return;
    if (chain.acquired.front() >= chain.images.size()) {
        chain.status = "no-enumerated-image";
        return;
    }
    chain.stagedIndex = chain.acquired.front();
    auto* source = chain.images[chain.stagedIndex].Get();
    if (!chain.staging) {
        source->GetDesc(&chain.desc);
        const auto& d = chain.desc;
        if ((d.MiscFlags & (D3D11_RESOURCE_MISC_HW_PROTECTED | D3D11_RESOURCE_MISC_RESTRICTED_CONTENT)) != 0) {
            chain.status = "protected";
            return;
        }
        if (d.SampleDesc.Count != 1 || !supported(d.Format)) {
            chain.status = "unsupported-format-or-samples";
            return;
        }
        const uint64_t bytes = uint64_t(d.Width) * d.Height * d.ArraySize * 4;
        if (bytes > kByteBudget - totalBytes) { chain.status = "staging-budget"; return; }
        D3D11_TEXTURE2D_DESC staging = d;
        staging.MipLevels = 1;
        staging.Usage = D3D11_USAGE_STAGING;
        staging.BindFlags = 0;
        staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging.MiscFlags = 0;
        ComPtr<ID3D11Device> device;
        source->GetDevice(&device);
        if (FAILED(device->CreateTexture2D(&staging, nullptr, &chain.staging))) {
            chain.status = "staging-allocation-failed";
            return;
        }
        device->GetImmediateContext(&chain.context);
        chain.stagingBytes = bytes;
        totalBytes += bytes;
    }
    for (UINT slice = 0; slice < chain.desc.ArraySize; ++slice) {
        const UINT sourceSub = D3D11CalcSubresource(0, slice, chain.desc.MipLevels);
        chain.context->CopySubresourceRegion(chain.staging.Get(), slice, 0, 0, 0, source, sourceSub, nullptr);
    }
    chain.flushed = false;
    chain.status = "staged";
}

void released(XrSwapchain handle, bool success) {
    if (!enabled()) return;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = chains.find(handle);
    if (it == chains.end()) return;
    auto& chain = it->second;
    if (!success) { chain.status = "release-rejected"; return; }
    if (!chain.acquired.empty()) chain.acquired.pop_front();
    chain.waited = false;
}

void finish_frame() {
    std::lock_guard<std::mutex> lock(mutex);
    if (remaining && --remaining == 0) {
        chains.clear();
        sessions.clear();
        totalBytes = 0;
    }
}

Image save(const XrSwapchainSubImage& sub, const std::string& trace, uint64_t frame, unsigned eye) {
    Image image;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = chains.find(sub.swapchain);
    if (it == chains.end()) { image.status = "unsupported-binding-or-swapchain"; return image; }
    auto& chain = it->second;
    image.status = chain.status;
    if (!chain.staging || std::strcmp(chain.status, "staged") != 0) return image;
    const auto& r = sub.imageRect;
    const auto& d = chain.desc;
    if (sub.imageArrayIndex >= d.ArraySize || r.offset.x < 0 || r.offset.y < 0 ||
        r.extent.width <= 0 || r.extent.height <= 0 ||
        int64_t(r.offset.x) + r.extent.width > d.Width ||
        int64_t(r.offset.y) + r.extent.height > d.Height) {
        image.status = "invalid-subimage";
        return image;
    }
    const std::string path = trace + "." + std::to_string(frame) + "." + std::to_string(eye) + ".ppm";
    std::vector<unsigned char> rgb(size_t(r.extent.width) * r.extent.height * 3);
    if (!chain.flushed) { chain.context->Flush(); chain.flushed = true; }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const auto deadline = GetTickCount64() + 20;
    HRESULT hr;
    do {
        hr = chain.context->Map(chain.staging.Get(), sub.imageArrayIndex, D3D11_MAP_READ,
                                D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (hr != DXGI_ERROR_WAS_STILL_DRAWING || GetTickCount64() >= deadline) break;
        Sleep(0);
    } while (true);
    if (FAILED(hr)) {
        image.status = hr == DXGI_ERROR_WAS_STILL_DRAWING ? "gpu-timeout" : "map-failed";
        return image;
    }
    const bool bgra = d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    size_t cursor = 0;
    for (int y = 0; y < r.extent.height; ++y) {
        const auto* row = static_cast<const unsigned char*>(mapped.pData) +
                          size_t(r.offset.y + y) * mapped.RowPitch + size_t(r.offset.x) * 4;
        for (int x = 0; x < r.extent.width; ++x, row += 4) {
            rgb[cursor++] = row[bgra ? 2 : 0];
            rgb[cursor++] = row[1];
            rgb[cursor++] = row[bgra ? 0 : 2];
        }
    }
    chain.context->Unmap(chain.staging.Get(), sub.imageArrayIndex);

    FILE* file = nullptr;
    if (fopen_s(&file, path.c_str(), "wb") != 0 || !file) {
        image.status = "file-open-failed";
        return image;
    }
    const bool written = fprintf(file, "P6\n%d %d\n255\n", r.extent.width, r.extent.height) > 0 &&
                         fwrite(rgb.data(), 1, rgb.size(), file) == rgb.size();
    const int closeResult = fclose(file);
    if (!written || closeResult != 0) { image.status = "file-write-failed"; return image; }
    image.status = "ok";
    image.file = path.substr(path.find_last_of("/\\") + 1);
    image.index = chain.stagedIndex;
    image.format = d.Format;
    image.srgb = d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    return image;
}
}
