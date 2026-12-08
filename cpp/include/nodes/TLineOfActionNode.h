#pragma once

#include <maya/MPxNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MNodeMessage.h>

#include "OzSimTools.h"

#include <unordered_map>

// tLineOfAction: drives the excitation of one or more tFiber from the length variation of one or
// more curves (position / velocity / acceleration). The law (raw signal r, Ratio remap) lives in OzSim.dll (control tool),
// the node collects the curve lengths and emits. The gain and the activation law live in the solver.
// Never writes into tFiber.excitation.
class TLineOfActionNode : public MPxNode
{
public:
    TLineOfActionNode() = default;
    ~TLineOfActionNode() override;

    void    postConstructor() override;
    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*    creator();
    static MStatus  initialize();

    // Channel box (and AE, which reads the flag): only the attributes of the current mode are shown
    static void     applyMode(const MObject& node);

    static MTypeId  typeId;
    static MString  typeName;

    // Inputs (long / short names identical to the reference where they exist)
    static MObject  aMaxExcitation;   // maxExcitation / laME  keyable [0, 1], default 1
    static MObject  aStretchBias;     // stretchBias / laSb    keyable, default 0
    static MObject  aPosSensitivity;  // posSensitivity / laPS keyable >= 0, default 1
    static MObject  aVelSensitivity;  // velSensitivity / laVS keyable >= 0, default 0
    static MObject  aAccSensitivity;  // accSensitivity / laAS keyable >= 0, default 0
    static MObject  aMode;            // mode / laMo  enum Standard = 0 (default, reference law), Ratio = 1
    static MObject  aRestExcitation;  // restExcitation / laRE  [0, 1], default 0 (remap: excitation at rho = 1)
    static MObject  aFullExcitationRatio; // fullExcitationRatio / laFR  >= 0, default 1 = off (remap: rho of full excitation)
    static MObject  aZeroExcitationRatio; // zeroExcitationRatio / laZR  >= 0, default 0 = off (remap: rho of zero excitation)
    static MObject  aOutputMin;       // outputMin / laOMn  [0, 1], default 0: setRange of the output, value at 0
    static MObject  aOutputMax;       // outputMax / laOMx  [0, 1], default 1: setRange of the output, value at 1
    // Shaping of the drive (OzSim 0.47, releaseAnticipation 0.48, docs/theory/fibers.rst "Anticipation"): all 0 = the law of 0.46
    static MObject  aAnticipation;    // anticipation / laAn  frames >= 0, default 0: the rise of the drive leads by this much
    static MObject  aReleaseAnticipation; // releaseAnticipation / laRA  frames >= 0, default 0: the fall of the drive leads by this much
    static MObject  aActivationTime;  // activationTime / laAT  frames >= 0, default 0: first-order rise
    static MObject  aDeactivationTime; // deactivationTime / laDT  frames >= 0, default 0: first-order fall
    static MObject  aSmoothSubsteps;  // smoothSubsteps / laSS  bool, default off: Hermite of the drive inside the frame
    static MObject  aCurves;          // curves / cRv  array of worldSpace nurbsCurve
    static MObject  aSolverParams;    // iSolverParams / isp
    static MObject  aIntegrator;      // iIntegrator / iInt  solver integrator (3 = QuasiStatic: vel = acc = 0)

    // Outputs
    static MObject  aOutLength;       // oLength / oLen  (m)
    static MObject  aOutData;         // oLineOfActionData / oLoAd
    static MObject  aOutExcitation;   // oExcitation / oEx  float [0, 1]; Standard mode: clamp(max * r) without the DLL gain, then setRange

    // Read-only channelBox display, Maya units (cm). Position term only; 0 = never reached / unknown.
    static MObject  aOutCurveLength;  // oCurveLength / oCLen  current total curve length L
    static MObject  aOutRestLength;   // oRestLength / oRLen  L0 captured at the start frame
    static MObject  aOutZeroLength;   // oZeroExcitationLength / oZLen  length where e_pos reaches 0
    static MObject  aOutFullLength;   // oFullExcitationLength / oFLen  length where e_pos saturates (Ratio only:
                                      // in Standard the gain lives in the DLL)

private:
    static void onAttributeChanged(MNodeMessage::AttributeMessage msg, MPlug& plug, MPlug& other, void* clientData);
    MCallbackId m_modeCallback = 0;
    // Deleting the line of action resets what it drove (in the delete modifier, undoable): a numeric plug (rest shape
    // weight) goes back to its default, a fiber receives an invalid LineOfActionData (no line of action).
    static void onAboutToDelete(MObject& node, MDGModifier& modifier, void* clientData);
    MCallbackId m_deleteCallback = 0;

    // The law and its state (L0 at the start frame, length / velocity of the last two frames) live in OzSim.dll: one control
    // tool per node (oz_tool_*, OZ_TOOL_LINE_OF_ACTION), created at the first compute, freed with the node
    OzToolHandle m_tool = nullptr;
    bool m_toolWarned = false;   // tool missing or refused (old OzSim.dll, struct_size): warned once per node
    bool m_curvesWarned = false; // curve list refused by oz_curves_length (or a curve unreadable): warned once per node
    static int sampleLength(void* user, int frame, double* values, int n_values);
    // Lengths (cm) served to the tool at other frames, kept while the shaping reads the neighbouring frames: cleared when the
    // freshly evaluated current frame differs from the kept one (the animation changed), at the start frame and when the
    // shaping is off
    std::unordered_map<int, double> m_lengthCache;
    bool m_cacheLengths = false;

    // Total curve length (cm) evaluated in the context of `frame`
    bool curvesLengthAtFrame(int frame, double& out);   // false when the curve list is refused (no length)
    void warnCurvesRefused();   // once per node (m_curvesWarned)
};
