#pragma once

#include <maya/MPxDeformerNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MPlugArray.h>
#include <maya/MMessage.h>

#include <map>
#include <vector>

// tRestShape: pulls the tissue rest state toward target meshes. Deformer on the mesh (paint
// map = per-vertex multiplier, FEMSolver extension), passthrough on the geometry, appends a RestShapeLayer to the
// GeoData payload chain. Everything is read per frame by the solver (no scene rebuild).
class TRestShapeNode : public MPxDeformerNode
{
public:
    TRestShapeNode() = default;
    ~TRestShapeNode() override;
    void postConstructor() override;   // delete guard of the payload chain (OzPayloadChain.h)

    MStatus deform(MDataBlock& data, MItGeometry& iter,
                   const MMatrix& localToWorld, unsigned int multiIndex) override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    // Painted map (Artisan) must dirty oGeo
    MStatus setDependentsDirty(const MPlug& plug, MPlugArray& plugArray) override;

    // A disconnected target keeps its last shape (like the reference): snapshot it into the stored cache
    MStatus connectionBroken(const MPlug& plug, const MPlug& otherPlug, bool asSrc) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Long / short names identical to the reference rest shape
    static MObject  aInGeo;              // iGeo / iGo
    static MObject  aSurfacePenalty;     // surfacePenalty / stf  float > 0, default 1
    static MObject  aAllowOverride;      // allowOverride / aOv  bool, default true (tAttributeOverride may drive this node)
    static MObject  aSurfacePenaltyExp;  // surfacePenaltyExp / stE  enum 10^0..10^12, default 10^6
    static MObject  aTarget;             // target / tgt  multi mesh (target.worldMesh)
    static MObject  aTargetWeight;       // targetWeight / wgt  multi double keyable, default 1
    static MObject  aTargetCache;        // targetCache / tgC  hidden storable multi doubleArray (world cm xyz)
    static MObject  aOutGeo;             // oGeo / oGo

private:
    // Last positions read per target index (world cm, N*3), source of aTargetCache snapshots
    std::map<int, std::vector<float>> m_lastPositions;
    // Mesh signature (vertices, face vertices, polygons) per index already checked, and the verdict
    struct TopoCheck { int nV = -1, nFV = -1, nP = -1; int tissueV = -1, tissueT = -1; bool ok = true; };
    std::map<int, TopoCheck> m_topo;
    MCallbackId m_deleteGuard = 0;
};
