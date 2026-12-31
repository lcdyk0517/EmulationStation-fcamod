#include "KmsHandoff.h"

#ifdef DARSOS_KMS_HANDOFF
#include "darsos_panel.h"
#include <SDL.h>
#include <SDL_syswm.h>
#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <png.h>
#include <sys/mman.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace KmsHandoff
{
	// SDL restores the original CRTC on window destruction. Remember its ID
	// before the first swap, without touching the visible boot logo.
	static int drm = -1;
	static uint32_t crtcId, fbId, width, height;

	void capture(SDL_Window* window)
	{
		drm = -1;
		SDL_SysWMinfo info{};
		SDL_VERSION(&info.version);
		if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_KMSDRM)
			return;

		int fd = info.info.kmsdrm.drm_fd;
		auto resources = drmModeGetResources(fd);
		if (!resources)
			return;

		for (int i = 0; i < resources->count_crtcs; i++) {
			auto crtc = drmModeGetCrtc(fd, resources->crtcs[i]);
			if (!crtc)
				continue;
			// Only the two built-in A527 panels. Leave HDMI alone.
			if (crtc->mode_valid && crtc->buffer_id && crtc->width == 720 &&
			    (crtc->height == 960 || crtc->height == 1280)) {
				drm = fd;
				crtcId = crtc->crtc_id;
				fbId = crtc->buffer_id;
				width = crtc->width;
				height = crtc->height;
			}
			drmModeFreeCrtc(crtc);
			if (drm >= 0)
				break;
		}
		drmModeFreeResources(resources);
		if (drm >= 0) SDL_Log("KMS handoff captured framebuffer %u (%u x %u)", fbId, width, height);
	}

	static bool draw(const char* file, uint32_t* dst, uint32_t stride, int rotation)
	{
		png_image png{};
		png.version = PNG_IMAGE_VERSION;
		if (!png_image_begin_read_from_file(&png, file))
			return false;
		if (png.width > 4096 || png.height > 4096 || png.width * png.height > 4096 * 2160) {
			png_image_free(&png);
			return false;
		}

		png.format = PNG_FORMAT_BGRA;
		std::vector<uint32_t> pixels(png.width * png.height);
		if (!png_image_finish_read(&png, nullptr, pixels.data(), 0, nullptr))
			return false;

		// Fit landscape artwork to the portrait scanout and letterbox it.
		const double scale = std::min(double(height) / png.width, double(width) / png.height);
		const unsigned w = std::max(1u, unsigned(png.width * scale + 0.5));
		const unsigned h = std::max(1u, unsigned(png.height * scale + 0.5));
		const unsigned left = (height - w) / 2, top = (width - h) / 2;
		for (unsigned y = 0; y < height; y++) {
			unsigned u = (rotation == 90 ? y : height - 1 - y) - left;
			for (unsigned x = 0; x < width; x++) {
				unsigned v = (rotation == 90 ? width - 1 - x : x) - top;
				uint32_t color = 0;
				if (u < w && v < h)
					color = pixels[(v * png.height / h) * png.width + u * png.width / w];
				dst[y * stride + x] = color | 0xff000000u;
			}
		}
		return true;
	}

	void prepare(Screen screen)
	{
		if (drm < 0)
			return;
		const int rotation = darsos_panel_rotation();
		if (rotation != 90 && rotation != 270)
			return;
		auto active = drmModeGetCrtc(drm, crtcId);
		if (!active)
			return;
		bool hidden = active->buffer_id && active->buffer_id != fbId;
		drmModeFreeCrtc(active);
		if (!hidden)
			return;

		auto fb = drmModeGetFB2(drm, fbId);
		if (!fb)
			return;

		uint64_t offset = 0;
		const unsigned pitch = fb->pitches[0];
		if (fb->pixel_format == DRM_FORMAT_ARGB8888 && fb->modifier == DRM_FORMAT_MOD_LINEAR &&
		    fb->width == width && fb->height == height * 2 && !fb->offsets[0] &&
		    pitch >= width * 4 && pitch <= 16384 && pitch % 4 == 0 && fb->handles[0] &&
		    !drmModeMapDumbBuffer(drm, fb->handles[0], &offset)) {
			size_t size = size_t(pitch) * height;
			void* mem = mmap(nullptr, size, PROT_WRITE, MAP_SHARED, drm, offset);
			if (mem != MAP_FAILED) {
				const char* file = screen == Screen::Launch ?
					"/roms/launchimages/launch.png" : "/roms/launchimages/shutdown.png";
				if (!draw(file, static_cast<uint32_t*>(mem), pitch / 4, rotation))
					memset(mem, 0, size);
				munmap(mem, size);
			}
		}
		for (auto handle : fb->handles)
			if (handle)
				drmCloseBufferHandle(drm, handle);
		drmModeFreeFB2(fb);
	}
}
#endif
