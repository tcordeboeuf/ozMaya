#pragma once

// Licence of a client build, as the loaded OzSim reports it (OzLicense.h): shown when the plug-in loads. Once it has expired the
// plug-in still loads, scenes open and the rigs can be edited (the fem command works): OzSim refuses to build the SOFA scene,
// so playing a scene simulates nothing. An OzSim without the entry, or an internal build, has no licence: nothing is shown.

namespace oz_license_check
{
    // Message at plug-in load: the studio and the expiry date of a licensed build (an error once expired)
    void show_at_load();
}
