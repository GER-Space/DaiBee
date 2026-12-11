#include "ac/AcState.h"

namespace daibee {

const char *toString(AcMode m)
{
    switch (m) {
    case AcMode::Auto: return "auto";
    case AcMode::Dry:  return "dry";
    case AcMode::Cool: return "cool";
    case AcMode::Heat: return "heat";
    case AcMode::Fan:  return "fan";
    }
    return "?";
}

const char *toString(AcFan f)
{
    switch (f) {
    case AcFan::Auto:   return "auto";
    case AcFan::Quiet:  return "quiet";
    case AcFan::Speed1: return "1";
    case AcFan::Speed2: return "2";
    case AcFan::Speed3: return "3";
    case AcFan::Speed4: return "4";
    case AcFan::Speed5: return "5";
    }
    return "?";
}

} // namespace daibee
