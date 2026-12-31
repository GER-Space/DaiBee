#pragma once
// NVS storage for the dry-out (bridge/DryOut) and the self clean program
// (bridge/SelfClean): settings, and the running dry-out / program, so a reboot or power
// cut cannot leave the fan running forever or the unit cooling at 18 C.

#include <optional>

#include "bridge/DryOut.h"
#include "bridge/SelfClean.h"

namespace daibee::DryOutStore {

DryOutSettings             loadSettings();
void                       saveSettings(const DryOutSettings &s);
std::optional<DryOutSaved> loadActive();
// Empty: no dry-out running, the stored one is removed.
void                       saveActive(const std::optional<DryOutSaved> &saved);

std::optional<SelfCleanSaved> loadSelfClean();
// Empty: the program is not running, the stored state is removed.
void                          saveSelfClean(const std::optional<SelfCleanSaved> &saved);

} // namespace daibee::DryOutStore
