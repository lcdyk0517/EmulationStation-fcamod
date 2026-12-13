#pragma once
#ifndef ES_APP_GUIS_ARKOS4CLONE_SDCARDCONTROL_H
#define ES_APP_GUIS_ARKOS4CLONE_SDCARDCONTROL_H

#include <string>

namespace SdCardControl
{
    enum class RomsMode
    {
        Sd1,   // main SD only:  /roms
        Sd2,   // SD2 only:      /roms2
        Dual   // SD1 + SD2:     /roms + /roms2 ([SD2] systems)
    };

    enum class ApplyResult
    {
        Applied,    // live config content was changed
        Unchanged,  // live config already matches the requested mode
        Failed      // variant file missing or could not be written
    };

    // ---- probing ----
    bool isSd2CardPresent();                            // /dev/mmcblk1 or /dev/mmcblk1p1 exists
    bool isMountPoint(const std::string& mountPoint);   // listed in /proc/mounts
    bool isRoms2Usable();                               // mounted on /roms2 and has >= 1 subdirectory
    bool hasRoms2Subdirs();                             // /roms2 directory itself has >= 1 subdirectory,
                                                        // mount state NOT checked - pair with isMountPoint()

    // ---- persistence (Settings key "RomsSdMode": sd1 / sd2 / dual) ----
    RomsMode getSavedMode();
    void setSavedMode(RomsMode mode);
    std::string modeToString(RomsMode mode);
    RomsMode modeFromString(const std::string& value);

    // Effective mode: falls back to Sd1 for this session when the saved mode
    // needs /roms2 but the card is missing, not mounted or empty. The saved
    // preference is kept so it recovers automatically on the next boot.
    RomsMode resolveEffectiveMode();

    // Copy /etc/emulationstation/es_systems.cfg.<sd1|sd2|dual> over the live
    // config (target follows SystemData::getConfigPath()). Missing variant
    // file keeps the current config untouched.
    ApplyResult applyCfg(RomsMode mode);

    // Mount /roms2 (fs-type detection via lsblk, uid/gid of the ark user).
    // Returns true when /roms2 is mounted afterwards.
    bool mountRoms2();

    // Keep the "# roms2" marker line in /etc/fstab in sync with the mode:
    // switching to sd2/dual appends it, switching back to sd1 deletes it
    // again. Best effort and idempotent; mounting itself stays with
    // mountRoms2().
    bool updateFstabEntry(RomsMode mode);

    // Sync missing subdirectories from /roms to /roms2.
    bool syncRoms2Dirs();

    enum class ToolsResult
    {
        Changed,    // /opt/system/Tools was rebound to the mode's tools dir
        Unchanged,  // it already showed the mode's tools dir
        Failed      // the bind mount could not be set up
    };

    // Point /opt/system/Tools at /roms2/tools in sd2/dual mode and back at
    // /roms/tools in sd1 mode, the way ArkOS's "Switch to SD2" does. The
    // "# roms2" fstab marker tells PortMaster its ports live on /roms2, and
    // PortMaster then expects its own files under /roms2/tools; with Tools
    // left on /roms/tools the PortMaster app and the port scripts use
    // different folders (runtimes, config and self-updates end up on the
    // wrong card). Before switching to /roms2/tools, top-level Tools entries
    // missing there are copied over from /roms/tools, except PortMaster
    // itself (too large to copy silently: install it again in this mode).
    ToolsResult bindToolsDir(RomsMode mode);

    // Startup hook: resolve mode, guarantee /roms2 mount for sd2/dual,
    // then apply the matching cfg before SystemData::loadConfig() runs.
    void applyRomsModeOnStartup();
}

#endif // ES_APP_GUIS_ARKOS4CLONE_SDCARDCONTROL_H
