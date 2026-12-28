#pragma once

#include "darsos_lut.h"
#include <SDL2/SDL_keyboard.h>
#include <SDL2/SDL_syswm.h>
#include <libdrm/drm.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace DarsosColor {
namespace detail {

constexpr const char *helper = "/usr/local/lib/darsos/a133-color";

inline bool haveDisp2() {
    return access(helper, X_OK) == 0 && access("/dev/disp", F_OK) == 0;
}

inline bool disp2(const Curve *curve) {
    char args[6][8];
    if (curve) {
        const int values[] = {curve->gamma[0], curve->gamma[1], curve->gamma[2],
                              curve->kelvin, curve->contrast, curve->black};
        for (int i = 0; i < 6; ++i)
            std::snprintf(args[i], sizeof(args[i]), "%d", values[i]);
    }

    // Use fixed paths and argv. Only this helper needs access to /dev/disp.
    const pid_t child = fork();
    if (child < 0)
        return false;
    if (!child) {
        if (curve)
            execl("/usr/bin/sudo", "sudo", "-n", helper, args[0], args[1], args[2],
                  args[3], args[4], args[5], (char *)nullptr);
        else
            execl("/usr/bin/sudo", "sudo", "-n", helper, "--probe", (char *)nullptr);
        _exit(127);
    }
    int result;
    while (waitpid(child, &result, 0) < 0)
        if (errno != EINTR)
            return false;
    return WIFEXITED(result) && WEXITSTATUS(result) == 0;
}

// A527's DE350 CRTC exposes a 1024-entry DRM LUT and the standard
// saturation/hue properties. Borrow SDL's DRM master only for this call.
// Never retain its fd across the window teardown when launching a game.
struct Output {
    int fd = -1;
    uint32_t crtc = 0, size = 0;

    bool find() {
#if defined(SDL_VIDEO_DRIVER_KMSDRM)
        SDL_Window *window = SDL_GL_GetCurrentWindow();
        if (!window)
            window = SDL_GetKeyboardFocus();
        SDL_SysWMinfo info{};
        SDL_VERSION(&info.version);
        if (!window || !SDL_GetWindowWMInfo(window, &info) ||
            info.subsystem != SDL_SYSWM_KMSDRM || info.info.kmsdrm.drm_fd < 0)
            return false;
        fd = info.info.kmsdrm.drm_fd;

        uint32_t ids[8]{};
        drm_mode_card_res res{};
        res.count_crtcs = 8;
        res.crtc_id_ptr = reinterpret_cast<uintptr_t>(ids);
        if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) || res.count_crtcs > 8)
            return false;
        for (unsigned i = 0; i < res.count_crtcs; ++i) {
            drm_mode_crtc c{};
            c.crtc_id = ids[i];
            if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &c))
                return false;
            if (!c.mode_valid)
                continue;
            // Do not guess which output is the panel if more than one is active.
            if (crtc || (c.gamma_size != 1024 && c.gamma_size != 256))
                return false;
            crtc = c.crtc_id;
            size = c.gamma_size;
        }
#endif
        return crtc != 0;
    }

    bool setLut(const Curve& curve) const {
        uint16_t bands[3][1024];
        for (int ch = 0; ch < 3; ++ch)
            curve.generate(bands[ch], size, ch);
        drm_mode_crtc_lut lut{};
        lut.crtc_id = crtc;
        lut.gamma_size = size;
        lut.red = reinterpret_cast<uintptr_t>(bands[0]);
        lut.green = reinterpret_cast<uintptr_t>(bands[1]);
        lut.blue = reinterpret_cast<uintptr_t>(bands[2]);
        return ioctl(fd, DRM_IOCTL_MODE_SETGAMMA, &lut) == 0;
    }

    struct Property {
        uint32_t id = 0;
        int value = 0;
    };

    bool chroma(Property& saturation, Property& hue) const {
        uint32_t ids[64]{};
        uint64_t values[64]{};
        drm_mode_obj_get_properties props{};
        props.obj_id = crtc;
        props.obj_type = DRM_MODE_OBJECT_CRTC;
        props.count_props = 64;
        props.props_ptr = reinterpret_cast<uintptr_t>(ids);
        props.prop_values_ptr = reinterpret_cast<uintptr_t>(values);
        if (ioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &props) || props.count_props > 64)
            return false;

        for (unsigned i = 0; i < props.count_props; ++i) {
            drm_mode_get_property p{};
            uint64_t bounds[2]{};
            p.prop_id = ids[i];
            p.values_ptr = reinterpret_cast<uintptr_t>(bounds);
            p.count_values = 2;
            if (ioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, &p) ||
                !(p.flags & DRM_MODE_PROP_RANGE) || (p.flags & DRM_MODE_PROP_IMMUTABLE) ||
                p.count_values != 2 || bounds[0] != 0 || bounds[1] != 100 || values[i] > 100)
                continue;

            Property *prop = !std::strcmp(p.name, "saturation") ? &saturation :
                             !std::strcmp(p.name, "hue") ? &hue : nullptr;
            if (prop) {
                prop->id = ids[i];
                prop->value = static_cast<int>(values[i]);
            }
            if (saturation.id && hue.id)
                return true;
        }
        return false;
    }

    bool setProperty(uint32_t id, int value) const {
        drm_mode_obj_set_property p{};
        p.obj_id = crtc;
        p.obj_type = DRM_MODE_OBJECT_CRTC;
        p.prop_id = id;
        p.value = value;
        return ioctl(fd, DRM_IOCTL_MODE_OBJ_SETPROPERTY, &p) == 0;
    }
};

} // namespace detail

inline bool available() {
    return detail::haveDisp2() ? detail::disp2(nullptr) : detail::Output().find();
}

inline bool hasChroma() {
    if (detail::haveDisp2())
        return false;
    detail::Output out;
    detail::Output::Property sat, hue;
    return out.find() && out.chroma(sat, hue);
}

inline bool apply(int red100, int green100, int blue100, int kelvin,
                  int contrast, int black, int saturation = 50, int hue = 50) {
    const Curve curve{{red100, green100, blue100}, kelvin, contrast, black};
    if (!curve.valid() || saturation < 0 || saturation > 100 || hue < 0 || hue > 100)
        return false;
    if (detail::haveDisp2())
        return detail::disp2(&curve);

    detail::Output out;
    if (!out.find())
        return false;
    detail::Output::Property s, h;
    if (!out.chroma(s, h))
        return out.setLut(curve);
    const bool changeSat = s.value != saturation, changeHue = h.value != hue;
    if (changeSat && !out.setProperty(s.id, saturation))
        return false;
    const bool hueOK = !changeHue || out.setProperty(h.id, hue);
    if (hueOK && out.setLut(curve))
        return true;
    if (hueOK && changeHue)
        out.setProperty(h.id, h.value);
    if (changeSat)
        out.setProperty(s.id, s.value);
    return false;
}

} // namespace DarsosColor
