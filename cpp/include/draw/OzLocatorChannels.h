#pragma once

// Rule of the Oz custom shapes (MPxLocatorNode: solver shape, tSolverDraw, tSolverRunup, tCache, tRivetLocator,
// tCutPlane): the inherited localPosition / localScale are kept out of the channel box. Set per node in
// postConstructor on the plugs (the inherited attributes are shared by every plugin locator of the session: never
// changed on the attribute itself).

#include <maya/MPxLocatorNode.h>
#include <maya/MPlug.h>

namespace oz_locator_channels
{

inline void hideLocalTransform(const MObject& node)
{
    for (const MObject* attr : {&MPxLocatorNode::localPosition, &MPxLocatorNode::localScale})
    {
        MPlug plug(node, *attr);
        plug.setKeyable(false);
        plug.setChannelBox(false);
        for (unsigned int c = 0; c < plug.numChildren(); ++c)
        {
            plug.child(c).setKeyable(false);
            plug.child(c).setChannelBox(false);
        }
    }
}

} // namespace oz_locator_channels
