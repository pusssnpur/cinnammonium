#pragma once

#include "profile/profile.h"
#include <string>
#include <vector>

namespace cinna::ipsw {

// Ported from iDroid tools/fwprep/launchd.go:
// Generates /private/var/db/com.apple.xpc.launchd/disabled.plist in the writable overlay
// so launchd skips absent SEP/hardware/telemetry daemons (fairplayd, watchdogd, DumpPanic,
// pairedsyncd, heard, driverkitd, etc.) instead of hanging or crash-looping before SpringBoard/Carousel.
bool write_launchd_disabled_plist(const std::string& overlay_dir, const profile::DeviceProfile& prof);

// Returns the ordered daemon boot list for a given Apple OS family.
std::vector<std::string> daemon_boot_sequence(OsFamily family);

} // namespace cinna::ipsw
