#pragma once

#include <maya/MPxNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MPointArray.h>
#include <maya/MIntArray.h>
#include <maya/MFloatArray.h>

#include <string>
#include <vector>

// tPart (docs/theory/fat.rst): concatenates the rest meshes of the source meshes of a multi-mesh
// body (fem -tissue -parts, fat = 2 parts: inner then outer) into ONE combined mesh, in the order of iPart[], world space,
// no weld. outMesh feeds the Orig shape of the sim mesh, which carries an ordinary tissue stack. oPartInfo (GeoData:
// part_paths / part_offsets / part_counts) tells tGeo which range of the sim mesh is which source mesh.
// A part that is not connected, or a vertex count that is not the one stored in partCounts, disables the tissue (error)
// and the node keeps outputting the last valid combined mesh, so the maps painted on the sim mesh keep their size.
// The combined mesh carries the UVs of the sources when every source has some (current UV set, like tPolyCombine).
class TPartNode : public MPxNode
{
public:
    TPartNode() = default;
    ~TPartNode() override = default;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    static MObject  aPart;          // iPart[] compound (logical index = part order)
    static MObject  aPartMesh;      // iPart[k].iPartMesh   - rest mesh (Orig shape) of the source mesh k
    static MObject  aPartMatrix;    // iPart[k].iPartMatrix - worldMatrix of its transform
    static MObject  aPartCounts;    // partCounts - vertex count of every part when the body was built (checked, empty = free)
    static MObject  aOutMesh;       // outMesh - combined mesh (world)
    static MObject  aOutPartInfo;   // oPartInfo - GeoData: part ranges and source transforms

private:
    void warnOnce(const std::string& reason);
    std::string m_warning;

    // Last valid combined mesh and ranges (held while a part is missing)
    MPointArray m_lastPoints;
    MIntArray   m_lastPolyCounts, m_lastPolyConnects;
    MFloatArray m_lastU, m_lastV;             // UVs of the combined mesh (empty when a part has none)
    MIntArray   m_lastUvCounts, m_lastUvIds;
    std::vector<std::string> m_lastPaths;
    std::vector<int>         m_lastOffsets, m_lastCounts;
};
