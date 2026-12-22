#include "StubPlatformGame.h"

#include <GL/glew.h>

#include <algorithm>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#undef STB_IMAGE_WRITE_IMPLEMENTATION

#include "platform/game/game.h"
#include "platform/renderer/renderer.h"

void StubPlatformGame::CaptureSaveThumbnail() {
    GLint viewport[4] = {};
    glGetIntegerv(GL_VIEWPORT, viewport);
    const int side = (std::min)(viewport[2], viewport[3]);
    if (side <= 0) return;

    std::vector<std::uint8_t> pixels(static_cast<size_t>(side) * side * 4);
    PlatformRenderer.ReadPixels(viewport[0] + (viewport[2] - side) / 2,
                                viewport[1] + (viewport[3] - side) / 2, side,
                                side, pixels.data());

    constexpr int size = 64;
    std::vector<std::uint8_t> rgb(size * size * 3);

    for (int y = 0; y < size; ++y) {
        const int sy = side - 1 - (y * side / size);
        for (int x = 0; x < size; ++x) {
            const int sx = x * side / size;
            const size_t src = (static_cast<size_t>(sy) * side + sx) * 4;
            std::copy_n(pixels.data() + src, 3,
                        rgb.data() + (y * size + x) * 3);
        }
    }

    std::vector<std::uint8_t> png;
    if (!stbi_write_png_to_func(
            [](void* context, void* data, int bytes) {
                auto& out = *static_cast<std::vector<std::uint8_t>*>(context);
                const auto* begin = static_cast<const std::uint8_t*>(data);
                out.insert(out.end(), begin, begin + bytes);
            },
            &png, size, size, 3, rgb.data(), size * 3))
        return;

    std::lock_guard<std::mutex> lock(thumbnailMutex);
    thumbnail.swap(png);
}

void StubPlatformGame::GetSaveThumbnail(std::uint8_t** data,
                                        unsigned int* size) {
    thread_local std::vector<std::uint8_t> snapshot;
    {
        std::lock_guard<std::mutex> lock(thumbnailMutex);
        snapshot.clear();
        snapshot.swap(thumbnail);
    }

    if (data) *data = snapshot.empty() ? nullptr : snapshot.data();
    if (size) *size = static_cast<unsigned int>(snapshot.size());
}

void StubPlatformGame::ReleaseSaveThumbnail() {
    std::lock_guard<std::mutex> lock(thumbnailMutex);
    thumbnail.clear();
}

namespace platform_internal {
IPlatformGame& PlatformGame_get() {
    static StubPlatformGame instance;
    return instance;
}
}  // namespace platform_internal
