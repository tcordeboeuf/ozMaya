#pragma once

#include <maya/MPxDeformerNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MItGeometry.h>
#include <maya/MDataBlock.h>
#include <maya/MPlugArray.h>

#include <vector>

// tAttachment — MPxDeformerNode (attachment node)
// Applied on the source mesh (tissue). The Maya Artisan weights = sourceWeights.
// Emet oAttachment (GeoData kind=Attachment) vers sofaSolverShape.iAttachment[].
// Applies no deformation (deform() is a passthrough).
class TAttachmentNode : public MPxDeformerNode
{
public:
    TAttachmentNode() = default;
    ~TAttachmentNode() override = default;

    // Passthrough — tAttachment does not deform the mesh
    MStatus deform(MDataBlock& block, MItGeometry& iter,
                   const MMatrix& mat, unsigned int multiIndex) override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    MStatus setDependentsDirty(const MPlug& plug, MPlugArray& plugArray) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Inputs
    static MObject  aInGeo2;           // iGeo2 / iGo2 — target (tissue or bone)
    static MObject  aAttachmentMode;   // attachmentMode / aMd — 0=fixed (ProximityFixed), 1=sliding (ProximitySliding)
    static MObject  aStiffness;        // stiffness / stf
    static MObject  aAllowOverride;    // allowOverride / aOv — bool, default true (tAttributeOverride may drive this node)
    static MObject  aStiffnessExp;     // stiffnessExp / stfE
    static MObject  aDamping;          // damping / damp
    static MObject  aMaintainOffset;   // maintainOffset / mOff — multiplier offset [0..N], default 1
    static MObject  aSlidingFriction;   // slidingFriction / sfr — tangential friction of the sliding modes [0, 1], default 0
    static MObject  aSlidingMassFactor; // slidingMassFactor / smf — kept rigid-mass fraction (sliding only), default 1
    static MObject  aInGeo1Data;      // iGeo1Data / iG1D — GeoData depuis tGeo.oGeo (rest pose source)
    static MObject  aInSolverParams;   // iSolverParams / isp — SolverParamData (optional: start_frame / current_frame)

    // Output
    static MObject  aOutAttachment;    // oAttachment / oAtt

    // Cache
    int   m_inputSignature = -1;
    bool  m_cacheDirty     = true;
    int   m_posHash        = 0;   // quantized src/tgt positions hash, only refreshed up to the start frame
    bool  m_posHashValid   = false;   // m_posHash computed at least once (the first compute hashes at any frame)
    std::vector<int>   m_cachedSourceIndices;
    std::vector<float> m_cachedSourceWeights;
    std::vector<int>   m_cachedTargetIndices;
    std::vector<int>   m_cachedTargetTriIndices;  // triangle indices (bone SVTriStitch)
    std::vector<float> m_cachedTargetRestPositions;
    std::vector<float> m_cachedTargetRestNormals;  // rest normals of the paired bone vertices
    std::vector<float> m_cachedRestLengths;   // L0 per-spring en cm
};
