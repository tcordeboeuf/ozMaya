#include "PartMapping.h"

#include <maya/MArrayDataHandle.h>
#include <maya/MDagPath.h>
#include <maya/MFnAttribute.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MIntArray.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>

#include <algorithm>

namespace part_mapping {

std::string deformed_transform(const MObject& deformer, unsigned int index)
{
    MFnDependencyNode fn(deformer);
    MPlug inputArr = fn.findPlug("input", false);
    MObject inGeoAttr = fn.attribute("inputGeometry");
    if (inputArr.isNull() || inGeoAttr.isNull()) return std::string();
    MPlug plug = inputArr.elementByLogicalIndex(index).child(inGeoAttr);

    // Upstream through the deformers below this one until the mesh the chain starts from (Orig shape)
    for (int guard = 0; guard < 256 && !plug.isNull(); ++guard)
    {
        MPlugArray src;
        plug.connectedTo(src, true, false);
        if (src.length() == 0) return std::string();
        const MPlug up = src[0];
        const MObject node = up.node();
        if (node.hasFn(MFn::kMesh))
        {
            MDagPath path;
            if (MDagPath::getAPathTo(node, path) != MS::kSuccess) return std::string();
            path.pop();
            return path.fullPathName().asChar();
        }
        MFnDependencyNode fnUp(node);
        MPlug next;
        if (up.isElement() && MFnAttribute(up.attribute()).name() == "outputGeometry")
        {
            MPlug upInputs = fnUp.findPlug("input", false);
            MObject upInGeo = fnUp.attribute("inputGeometry");
            if (!upInputs.isNull() && !upInGeo.isNull())
                next = upInputs.elementByLogicalIndex(up.logicalIndex()).child(upInGeo);
        }
        else
        {
            const char* names[3] = {"inputGeometry", "inputPolymesh", "inMesh"};
            for (const char* n : names)
            {
                next = fnUp.findPlug(n, false);
                if (!next.isNull() && !next.isArray()) break;
                next = MPlug();
            }
        }
        plug = next;
    }
    return std::string();
}

bool read_weights(MDataBlock& data, const MObject& weightListAttr,
                  const MObject& weightsAttr, const GeoPayload& payload, float unpainted,
                  std::vector<float>& out)
{
    const int nv = (int)payload.positions.size() / 3;
    out.assign((size_t)nv, unpainted);
    if (nv <= 0) return false;

    // One geometry per deformer (the combined sim mesh of a multi-part body is an ordinary mesh): weightList[0].
    MArrayDataHandle wlH = data.inputArrayValue(weightListAttr);
    if (wlH.jumpToElement(0) != MS::kSuccess) return false;
    MArrayDataHandle wH(wlH.inputValue().child(weightsAttr));
    const unsigned int nElem = wH.elementCount();
    if (nElem == 0) return false;
    std::fill(out.begin(), out.end(), 1.f);  // Maya default for unstored elements
    for (unsigned int e = 0; e < nElem; ++e, wH.next())
    {
        const unsigned int idx = wH.elementIndex();
        if ((int)idx < nv) out[idx] = wH.inputValue().asFloat();
    }
    return true;
}

} // namespace part_mapping
