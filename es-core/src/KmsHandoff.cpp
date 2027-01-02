#include "KmsHandoff.h"

#ifdef DARSOS_A33_KMS
#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <png.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <vector>

namespace
{
	// The Smart Pro kernel rotates its logical 1280x720 output with G2D.
	// Use logical KMS coordinates on landscape and square panels alike.
	bool draw(const char* path, uint32_t* dst, unsigned width, unsigned height)
	{
		png_image png{};
		png.version = PNG_IMAGE_VERSION;
		if (!png_image_begin_read_from_file(&png, path))
			return false;
		png.format = PNG_FORMAT_BGRA;
		const unsigned w = png.width, h = png.height;
		if (!w || !h || w > 4096 || h > 4096 || w * h > 4096 * 2160) {
			png_image_free(&png);
			return false;
		}
		std::vector<uint32_t> pixels(w * h);
		if (!png_image_finish_read(&png, nullptr, pixels.data(), 0, nullptr))
			return false;

		const double scale = std::min(double(width) / w, double(height) / h);
		const unsigned sw = std::max(1u, unsigned(w * scale + 0.5));
		const unsigned sh = std::max(1u, unsigned(h * scale + 0.5));
		const unsigned left = (width - sw) / 2, top = (height - sh) / 2;
		if (sw != width || sh != height)
			std::fill_n(dst, width * height, 0u);
		for (unsigned y = 0; y < sh; ++y) {
			auto row = dst + (top + y) * width + left;
			auto src = pixels.data() + (y * h / sh) * w;
			if (sw == w)
				std::memcpy(row, src, w * sizeof(*src));
			else
				for (unsigned x = 0; x < sw; ++x)
					row[x] = src[x * w / sw];
		}
		return true;
	}

	bool present(int fd, const char* image)
	{
		std::unique_ptr<drmVersion, decltype(&drmFreeVersion)> version(drmGetVersion(fd), drmFreeVersion);
		if (!version || !version->name)
			return false;
		const bool sun4i = std::strcmp(version->name, "sun4i-drm") == 0;
		if (!sun4i && std::strcmp(version->name, "a133-kms") != 0)
			return false;
		std::unique_ptr<drmModeRes, decltype(&drmModeFreeResources)> res(drmModeGetResources(fd), drmModeFreeResources);
		if (!res || res->count_connectors != 1 || res->count_crtcs != 1)
			return false;
		std::unique_ptr<drmModeConnector, decltype(&drmModeFreeConnector)> panel(
			drmModeGetConnector(fd, res->connectors[0]), drmModeFreeConnector);
		if (!panel || panel->connection != DRM_MODE_CONNECTED || panel->count_modes != 1)
			return false;

		if (sun4i && panel->connector_type != DRM_MODE_CONNECTOR_DSI)
			return false;
		auto& mode = panel->modes[0];
		const unsigned w = mode.hdisplay, h = mode.vdisplay;
		if (!((w == 640 && h == 480) || (w == 720 && h == 720) ||
		      (w == 1024 && h == 768) || (w == 1280 && h == 720)))
			return false;
		uint32_t handles[4]{}, pitches[4]{}, offsets[4]{}, fb = 0;
		uint64_t size = 0, offset = 0;
		if (drmModeCreateDumbBuffer(fd, w, h, 32, 0, handles, pitches, &size) ||
		    pitches[0] != 4 * w || size < pitches[0] * h ||
		    drmModeMapDumbBuffer(fd, handles[0], &offset))
			return false;
		const size_t bytes = pitches[0] * h;
		void* map = mmap(nullptr, bytes, PROT_WRITE, MAP_SHARED, fd, offset);
		if (map == MAP_FAILED)
			return false;
		bool ready = draw(image, static_cast<uint32_t*>(map), w, h);
		munmap(map, bytes);
		if (!ready || drmModeAddFB2(fd, w, h, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &fb, 0))
			return false;
		return drmModeSetCrtc(fd, res->crtcs[0], fb, 0, 0, res->connectors, 1, &mode) == 0;
	}
}

void KmsHandoff::show(Screen screen)
{
	release();
	const char* path = screen == Launch ? "/roms/launchimages/launch.png" : "/roms/launchimages/shutdown.png";
	const char* card = std::getenv("DARSOS_ES_DRM_CARD");
	if (!card || !*card)
		card = "/dev/dri/card0";
	constexpr size_t prefix = sizeof("/dev/dri/card") - 1;
	if (std::strncmp(card, "/dev/dri/card", prefix) || !card[prefix] ||
	    std::strspn(card + prefix, "0123456789") != std::strlen(card + prefix))
		return;
	fd = open(card, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return;
	if (drmIsMaster(fd) != 1 || !present(fd, path) || drmDropMaster(fd)) {
		release();
		return;
	}
	// Shutdown can immediately terminate ES and blank this buffer. Never
	// delay game startup or hold DRM master while the image is visible.
	if (screen == Shutdown)
		usleep(500000);
}

void KmsHandoff::release()
{
	// Closing the owning file releases the FB and its dumb buffer, including
	// partial allocations on failure. Never disable a successor's CRTC.
	if (fd >= 0) {
		close(fd);
		fd = -1;
	}
}
#endif
