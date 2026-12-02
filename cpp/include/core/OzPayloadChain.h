#pragma once

#include <maya/MDGModifier.h>
#include <maya/MFileIO.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MNodeMessage.h>
#include <maya/MObject.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>

// Payload chain (GeoData) of a body: tGeo.oGeo -> tTissue | tCloth -> tTets -> tMaterial
// (-> tMaterial | tFiber | tRestShape | tCollisionMap)* -> sofaSolverShape.iGeo[i]. A link of the chain deleted by hand
// (delete, Node Editor, Outliner) would cut it and leave the solver without the body: before the delete, the payload
// upstream of its iGeo is connected to every consumer of its oGeo. The connections go into the modifier of the delete,
// so its undo restores the chain as it was. fem -remove reconnects first: the guard then finds no consumer left.
namespace oz_payload_chain
{

inline void onAboutToDelete(MObject& node, MDGModifier& modifier, void*)
{
    if (MFileIO::isReadingFile() || MFileIO::isNewingFile() || MFileIO::isOpeningFile()) return;
    const MFnDependencyNode fn(node);
    const MPlug in = fn.findPlug("iGeo", false), out = fn.findPlug("oGeo", false);
    if (in.isNull() || out.isNull()) return;
    MPlugArray src, dst;
    in.connectedTo(src, true, false);
    out.connectedTo(dst, false, true);
    if (src.length() == 0 || src[0].node() == node) return;
    // The disconnects are applied before the connects: a disconnect and a connect of the same destination queued together
    // in the delete's modifier make the whole delete fail (sofaSolverShape.iGeo[k], tAttachment.iGeo2...).
    MPlugArray consumers;
    for (unsigned int i = 0; i < dst.length(); ++i)
    {
        if (dst[i].node() == node) continue;
        modifier.disconnect(out, dst[i]);
        consumers.append(dst[i]);
    }
    if (consumers.length() == 0) return;
    modifier.doIt();
    for (unsigned int i = 0; i < consumers.length(); ++i)
        modifier.connect(src[0], consumers[i]);
}

// postConstructor of a link of the chain; the id is removed by the destructor
inline MCallbackId installDeleteGuard(MObject node)
{
    return MNodeMessage::addNodeAboutToDeleteCallback(node, onAboutToDelete, nullptr);
}

} // namespace oz_payload_chain
