#include "ipsw/launchd_prune.h"
#include "common/log.h"

#include <filesystem>
#include <fstream>

namespace cinna::ipsw {

namespace {

// Ported directly from iDroid's launchdDisabledLabels (tools/fwprep/launchd.go):
const char* kDisabledLabels[] = {
    "com.apple.fairplayd.H2",
    "com.apple.fairplayd.A2",
    "com.apple.watchdogd",
    "com.apple.DumpPanic",
    "com.apple.dt.remotepairingdeviced",
    "com.apple.nanoprefsyncd.2",
    "com.apple.wcd",
    "com.apple.pairedsyncd",
    "com.apple.bulletindistributord",
    "com.apple.brook.brookcompaniond",
    "com.apple.nanophone",
    "com.apple.magicswitchd.companion",
    "com.apple.companioninferenceserviced",
    "com.apple.replicatord",
    "com.apple.nanotimekitcompaniond",
    "com.apple.watchpresenced",
    "com.apple.visioncompaniond",
    "com.apple.accessibility.heard",
    "com.apple.iomfb_bics_daemon",
    "com.apple.iomfb_fdr_loader",
    "com.apple.mtmergeprops",
    "com.apple.batterytrapd",
    "com.apple.peakpowermanagerd",
    "com.apple.accessoryupdaterd",
    "com.apple.driverkitd",
    "com.apple.appleh13camerad",
    "com.apple.dietappleh13camerad",
    "com.apple.uarpassetmanagerd",
    "com.apple.uarpd",
    "com.apple.uarphidd",
    "com.apple.uarppersonalizationd",
    "com.apple.usbsmartcardreaderd",
    "com.apple.retimerd",
    "com.apple.ioupsd",
    "com.apple.wifiFirmwareLoader",
    "com.apple.corerepaird",
};

} // namespace

bool write_launchd_disabled_plist(const std::string& overlay_dir, const profile::DeviceProfile& prof) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path db_dir = fs::path(overlay_dir) / "private/var/db/com.apple.xpc.launchd";
    fs::create_directories(db_dir, ec);

    std::ofstream f(db_dir / "disabled.plist");
    if (!f.is_open()) return false;

    f << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      << "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
      << "<plist version=\"1.0\">\n<dict>\n";
    for (const char* label : kDisabledLabels) {
        f << "  <key>" << label << "</key>\n  <true/>\n";
    }
    if (prof.os_family == OsFamily::watchOS) {
        // Ensure watchOS skips companion pairing lock
        f << "  <key>com.apple.nanoregistryd</key>\n  <true/>\n";
    }
    f << "</dict>\n</plist>\n";

    CINNA_LOGI("launchd_prune", "Wrote disabled.plist (%zu pruned daemons) for %s",
               sizeof(kDisabledLabels) / sizeof(kDisabledLabels[0]),
               os_family_name(prof.os_family));
    return true;
}

std::vector<std::string> daemon_boot_sequence(OsFamily family) {
    switch (family) {
        case OsFamily::iOS:
        case OsFamily::iPadOS:
            return {
                "/usr/sbin/notifyd",
                "/usr/sbin/cfprefsd",
                "/usr/libexec/backboardd",
                "/System/Library/CoreServices/SpringBoard.app/SpringBoard",
            };
        case OsFamily::watchOS:
            return {
                "/usr/sbin/notifyd",
                "/usr/sbin/cfprefsd",
                "/usr/libexec/backboardd",
                "/System/Library/CoreServices/Carousel.app/Carousel",
            };
        case OsFamily::macOS:
            return {
                "/usr/sbin/notifyd",
                "/usr/sbin/cfprefsd",
                "/System/Library/CoreServices/Finder.app/Contents/MacOS/Finder",
            };
    }
    return {};
}

} // namespace cinna::ipsw
