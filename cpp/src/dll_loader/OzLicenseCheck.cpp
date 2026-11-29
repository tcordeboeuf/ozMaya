#include "dll_loader/OzLicenseCheck.h"
#include "dll_loader/OzSimLoader.h"

#include <maya/MGlobal.h>
#include <maya/MString.h>

namespace oz_license_check
{
    void show_at_load()
    {
        if (!oz_sim_loader::is_loaded() || !oz_sim_loader::license_info) return;
        OzLicenseInfo info{};
        info.struct_size = (int32_t)sizeof(OzLicenseInfo);
        if (oz_sim_loader::license_info(&info) != OZ_SIM_OK || !info.licensed) return;
        if (info.expired)
            MGlobal::displayError(MString("[Oz] licence of ") + info.studio + " expired on " + info.expiry
                                  + ": scenes open and rigs can be edited, the simulation is refused. Contact the supplier of Oz "
                                    "for a new build.");
        else
            MGlobal::displayInfo(MString("[Oz] licensed to ") + info.studio + " until " + info.expiry + " ("
                                 + info.days_left + " days left)");
    }
}
