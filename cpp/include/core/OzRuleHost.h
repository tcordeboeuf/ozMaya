#pragma once
// Shows what a Maya-free host rule returned (OzRuleCommon.h) the way the nodes showed it themselves: warnings and errors in the
// script editor, info lines as info, logs in the Oz log.
#include "OzRuleCommon.h"
#include "FEMLog.h"

#include <maya/MGlobal.h>
#include <maya/MString.h>

#include <vector>

namespace oz_rule_host {

inline void show(const std::vector<oz_rules::Message>& messages)
{
    for (const oz_rules::Message& m : messages)
    {
        switch (m.kind)
        {
        case oz_rules::Message::Log:     FEM_LOG(m.text); break;
        case oz_rules::Message::Info:    MGlobal::displayInfo(MString(m.text.c_str())); break;
        case oz_rules::Message::Warning: MGlobal::displayWarning(MString(m.text.c_str())); break;
        case oz_rules::Message::Error:   MGlobal::displayError(MString(m.text.c_str())); break;
        }
    }
}

} // namespace oz_rule_host
