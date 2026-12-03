#pragma once

#include <maya/MPxLocatorNode.h>
#include "OzLocatorChannels.h"
#include "OzDeleteReset.h"
#include <maya/MPxDrawOverride.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MColor.h>
#include <maya/MMatrix.h>
#include <maya/MPoint.h>

// tSolverRunup: the runup of a solver (runupWeight / affect*), split out of sofaSolverShape.
// Locator under its own transform (child of the tSolverTransform). Its oRunup compound feeds sofaSolverShape.iRunup;
// an unconnected iRunup keeps the neutral runup (weight 1, nothing affected). The shape only draws a marker; the Maya HUD
// (python/oz_maya/ui/fem_hud.py) shows the weight.
class TSolverRunupNode : public MPxLocatorNode
{
public:
    TSolverRunupNode() = default;
    ~TSolverRunupNode() override { if (m_deleteCallback) MMessage::removeCallback(m_deleteCallback); }

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    void draw(M3dView&, const MDagPath&, M3dView::DisplayStyle, M3dView::DisplayStatus) override {}
    bool isBounded() const override { return false; }
    // localPosition / localScale kept out of the channel box (rule of the Oz custom shapes)
    // Deleted: the plugs it drives go back to their default (OzDeleteReset.h)
    void postConstructor() override
    {
        oz_locator_channels::hideLocalTransform(thisMObject());
        m_deleteCallback = oz_delete_reset::install(thisMObject());
    }

    static void*   creator();
    static MStatus initialize();

    static MTypeId typeId;
    static MString typeName;
    static MString drawDbClassification;

    // Runup attributes (reference solver names, moved from sofaSolverShape)
    static MObject aRunupWeight;
    static MObject aAffectInertialDamping;
    static MObject aAffectSolverGravity;
    static MObject aAffectRestShapeEnvelope;
    static MObject aAffectRestScaleEnvelope;
    static MObject aAffectPressureEnvelope;
    static MObject aAffectSurfaceTensionEnvelope;
    static MObject aAffectFiberExcitation;
    static MObject aAffectGlueEnvelope;       // contact glue of every body (tissue / cloth envelope and bone scalar); last of the compound
    static MObject aAffectIntegratorHistory;  // BDF2 / TR-BDF2 memory of the previous steps (0 = BE: teleport at the runup start)
    static MObject aRunupInertialLaw;        // hidden: 0 FEMSolver (default), 1 reference (comparisons only)
    static MObject aEnableDampingProbes;     // off = every tDampingProbe contributes 0
    static MObject aSolverTeleport;          // first step (start frame -> start frame + 1) solved with 1 substep

    // Per value multiplier in [0, 1] (default 1, keyable), used instead of runupWeight while its affect flag is off:
    // the animation of one kind of value can be offset from the runup
    static MObject aInertialDampingMultiplier;
    static MObject aSolverGravityMultiplier;
    static MObject aRestShapeEnvelopeMultiplier;
    static MObject aRestScaleEnvelopeMultiplier;
    static MObject aPressureEnvelopeMultiplier;
    static MObject aSurfaceTensionEnvelopeMultiplier;
    static MObject aFiberExcitationMultiplier;
    static MObject aIntegratorHistoryMultiplier;
    static MObject aGlueEnvelopeMultiplier;
    static MObject aAffectNumericalDamping;   // sofaSolverShape.numericalDamping goes from 1 (weight 0) to its value; after the glue
    static MObject aNumericalDampingMultiplier;
    static MObject aAffectFieldEnvelope;      // every field force (fem -field) times the weight; after the numerical damping
    static MObject aFieldEnvelopeMultiplier;

    // inertialDamping remap of every body of the scene: d -> clamp(d, min, max) (keyable, default 0 / 1 = unchanged)
    static MObject aInertialDampingRemapMin;
    static MObject aInertialDampingRemapMax;

    // Draw
    static MObject aSize;                    // half-length of the marker cross (cm)
    static MObject aColor;

    // Output compound -> sofaSolverShape.iRunup (same children order and types): the effective weight of each value,
    // affect ? runupWeight : multiplier (1 = no effect), and the inertialDamping runup law
    static MObject aOutRunup;
    static MObject aOutInertialDampingWeight;
    static MObject aOutSolverGravityWeight;
    static MObject aOutRestShapeEnvelopeWeight;
    static MObject aOutRestScaleEnvelopeWeight;
    static MObject aOutPressureEnvelopeWeight;
    static MObject aOutSurfaceTensionEnvelopeWeight;
    static MObject aOutFiberExcitationWeight;
    static MObject aOutIntegratorHistoryWeight;
    static MObject aOutInertialDampingRemapMin;
    static MObject aOutInertialDampingRemapMax;
    static MObject aOutRunupInertialLaw;
    static MObject aOutSolverTeleport;
    static MObject aOutEnableDampingProbes;
    static MObject aOutGlueEnvelopeWeight;   // appended after the plain values (sofaSolverShape.iGlueEnvelopeWeight)
    static MObject aOutNumericalDampingWeight;   // appended after the glue (sofaSolverShape.iNumericalDampingWeight)
    static MObject aOutFieldEnvelopeWeight;      // appended at the END of the compound (sofaSolverShape.iFieldEnvelopeWeight)

private:
    MCallbackId m_deleteCallback = 0;
};

// Per-draw copy of the data (addUIDrawables is read-only)
struct TSolverRunupData : public MUserData
{
    TSolverRunupData() : MUserData() {}

    MColor  color = MColor(1.f, 0.8f, 0.1f, 1.f);
    float   size  = 1.f;
    MMatrix handle;                          // inclusive matrix of the locator
};

class TSolverRunupOverride : public MHWRender::MPxDrawOverride
{
public:
    static MHWRender::MPxDrawOverride* creator(const MObject& obj);

    ~TSolverRunupOverride() override = default;

    MHWRender::DrawAPI supportedDrawAPIs() const override;

    // Drawn in world space (marker placed with the inclusive matrix): no object transform
    MMatrix transform(const MDagPath&, const MDagPath&) const override { return MMatrix::identity; }
    bool    isBounded(const MDagPath&, const MDagPath&) const override { return false; }

    MUserData* prepareForDraw(const MDagPath& objPath, const MDagPath& cameraPath,
                              const MHWRender::MFrameContext& frameContext, MUserData* oldData) override;

    void addUIDrawables(const MDagPath& objPath, MHWRender::MUIDrawManager& drawManager,
                        const MHWRender::MFrameContext& frameContext, const MUserData* data) override;

    bool hasUIDrawables() const override { return true; }

private:
    explicit TSolverRunupOverride(const MObject& obj);
};
