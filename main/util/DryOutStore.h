#pragma once
// NVS storage for the dry-out (bridge/DryOut): settings, and the running dry-out so a
// reboot or power cut cannot leave the fan running forever.

#include <optional>

#include "bridge/DryOut.h"

namespace daibee::DryOutStore {

DryOutSettings             loadSettings();
void                       saveSettings(const DryOutSettings &s);
std::optional<DryOutSaved> loadActive();
// Empty: no dry-out running, the stored one is removed.
void                       saveActive(const std::optional<DryOutSaved> &saved);

} // namespace daibee::DryOutStore
