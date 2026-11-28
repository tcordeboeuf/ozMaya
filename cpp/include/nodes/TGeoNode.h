#pragma once

#include "OzMeshSurface.h"

#include <maya/MPxNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

#include <string>

// Extracts the geometric data of a Maya mesh and packs it into GeoData.
class TGeoNode : public MPxNode
{
public:
    TGeoNode() = default;
    ~TGeoNode() override = default;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Rename of a mesh, a transform or an Oz node: dirties the bodies whose payload holds the old name (plugin load / unload)
    static void installRenameCallback();
    static void removeRenameCallback();

    // Inputs
    static MObject  aInMesh;           // mesh Maya (rest pose, shape originale)
    static MObject  aInSolverParams;   // legacy SolverParamData input: not read, affects nothing (old scenes connect it)
    static MObject  aInNeutralMatrix;  // iNeutralMesh / iNMh — worldMatrix of the mesh transform
    // Multi-mesh body (iInMesh = the combined sim mesh of a tPart): ranges and source transforms of the parts
    static MObject  aInPartInfo;       // iPartInfo / ipi - GeoData from tPart.oPartInfo
    static MObject  aInFatData;        // iFatData — GeoData from tFat.oFat (fat block, two-part body)
    // Oz id of the body (ozId / ozid): UUID string, stored, set by oz_body_id (OzBodyId.h), copied to the payload oz_id
    static MObject  aOzId;

    // Output
    static MObject  aOutGeo;           // GeoData — populated payload

private:
    // Disabled fat body: emits a warning once per distinct reason
    void warnFat(const std::string& reason);
    std::string m_fatWarning;
    oz_mesh_surface::Cache m_surface;   // triangulation kept while the polygons do not change
};
