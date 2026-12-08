#include "TLineOfActionNode.h"
#include "LineOfActionData.h"
#include "SolverParamData.h"
#include "OzDeleteReset.h"
#include "dll_loader/OzSimLoader.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnNumericData.h>
#include <maya/MFnNurbsCurve.h>
#include <maya/MFnGeometryData.h>
#include <maya/MMatrix.h>
#include <maya/MPointArray.h>
#include <maya/MDoubleArray.h>
#include <maya/MFnPluginData.h>
#include <maya/MArrayDataHandle.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MTime.h>
#include <maya/MGlobal.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>
#include <maya/MDGModifier.h>
#include <maya/MFileIO.h>
#include <maya/MDGContext.h>
#include <maya/MDGContextGuard.h>

#include <vector>


namespace {

// The curves of one evaluation as the OzCurve list of OzSim.dll (oz_curves_length). The arrays are flat; the pointers are
// bound once every curve is added (total).
struct CurveList
{
    std::vector<OzCurve> curves;
    std::vector<double>  cvs, weights, knots;
    std::vector<size_t>  cvOff, knotOff;
    std::vector<char>    rational;

    // World-space CVs: the curve data keeps its transform as a separate matrix (like the worldMesh data), applied here
    bool add(const MObject& curveObj)
    {
        MFnNurbsCurve fn(curveObj);
        MPointArray pts;
        MDoubleArray kn;
        if (fn.getCVs(pts, MSpace::kObject) != MS::kSuccess || fn.getKnots(kn) != MS::kSuccess) return false;
        MMatrix m;
        MFnGeometryData fnGeo(curveObj);
        const bool moved = fnGeo.matrixIsNotIdentity();
        if (moved) fnGeo.getMatrix(m);
        const unsigned int n = pts.length();
        bool rat = false;
        for (unsigned int i = 0; i < n; ++i) if (pts[i].w != 1.0) rat = true;
        OzCurve c = {};
        c.degree  = (int32_t)fn.degree();
        c.form    = (int32_t)fn.form();
        c.n_cvs   = (int32_t)n;
        c.n_knots = (int32_t)kn.length();
        cvOff.push_back(cvs.size());
        knotOff.push_back(knots.size());
        rational.push_back(rat ? 1 : 0);
        for (unsigned int i = 0; i < n; ++i)
        {
            MPoint p(pts[i].x, pts[i].y, pts[i].z);
            if (moved) p *= m;
            cvs.push_back(p.x); cvs.push_back(p.y); cvs.push_back(p.z);
            if (rat) weights.push_back(pts[i].w);
        }
        for (unsigned int i = 0; i < kn.length(); ++i) knots.push_back(kn[i]);
        curves.push_back(c);
        return true;
    }

    // Total length (host units) through OzSim.dll; false when the DLL is missing or refuses a curve
    bool total(double& out)
    {
        out = 0.0;
        if (curves.empty()) return true;
        if (!oz_sim_loader::is_loaded() || !oz_sim_loader::curves_length) return false;
        size_t wOff = 0;
        for (size_t i = 0; i < curves.size(); ++i)
        {
            curves[i].cvs   = cvs.data() + cvOff[i];
            curves[i].knots = knots.data() + knotOff[i];
            if (rational[i]) { curves[i].weights = weights.data() + wOff; wOff += (size_t)curves[i].n_cvs; }
        }
        return oz_sim_loader::curves_length(curves.data(), (int32_t)curves.size(), &out) == OZ_SIM_OK;
    }
};

}   // namespace

MTypeId TLineOfActionNode::typeId   = MTypeId(0x0012770C);
MString TLineOfActionNode::typeName = "tLineOfAction";

MObject TLineOfActionNode::aMaxExcitation;
MObject TLineOfActionNode::aStretchBias;
MObject TLineOfActionNode::aPosSensitivity;
MObject TLineOfActionNode::aVelSensitivity;
MObject TLineOfActionNode::aAccSensitivity;
MObject TLineOfActionNode::aMode;
MObject TLineOfActionNode::aRestExcitation;
MObject TLineOfActionNode::aFullExcitationRatio;
MObject TLineOfActionNode::aZeroExcitationRatio;
MObject TLineOfActionNode::aOutputMin;
MObject TLineOfActionNode::aOutputMax;
MObject TLineOfActionNode::aAnticipation;
MObject TLineOfActionNode::aReleaseAnticipation;
MObject TLineOfActionNode::aActivationTime;
MObject TLineOfActionNode::aDeactivationTime;
MObject TLineOfActionNode::aSmoothSubsteps;
MObject TLineOfActionNode::aOutExcitation;
MObject TLineOfActionNode::aCurves;
MObject TLineOfActionNode::aSolverParams;
MObject TLineOfActionNode::aIntegrator;
MObject TLineOfActionNode::aOutLength;
MObject TLineOfActionNode::aOutData;
MObject TLineOfActionNode::aOutCurveLength;
MObject TLineOfActionNode::aOutRestLength;
MObject TLineOfActionNode::aOutZeroLength;
MObject TLineOfActionNode::aOutFullLength;

void* TLineOfActionNode::creator() { return new TLineOfActionNode(); }

void TLineOfActionNode::postConstructor()
{
    MPxNode::postConstructor();
    MObject node = thisMObject();
    m_modeCallback = MNodeMessage::addAttributeChangedCallback(node, onAttributeChanged, nullptr);
    m_deleteCallback = MNodeMessage::addNodeAboutToDeleteCallback(node, onAboutToDelete, nullptr);
    applyMode(node);
    // Read-only display lengths: visible in the channel box, not editable
    for (const MObject& a : {aOutCurveLength, aOutRestLength, aOutZeroLength, aOutFullLength})
        MPlug(node, a).setLocked(true);
}

TLineOfActionNode::~TLineOfActionNode()
{
    if (m_modeCallback) MMessage::removeCallback(m_modeCallback);
    if (m_deleteCallback) MMessage::removeCallback(m_deleteCallback);
    if (m_tool && oz_sim_loader::is_loaded()) oz_sim_loader::tool_destroy(m_tool);
}

// oz_tool_sample_fn: the total curve length (cm) at another frame (L0 at the start frame)
int TLineOfActionNode::sampleLength(void* user, int frame, double* values, int n_values)
{
    if (n_values < OZ_LOA_C_COUNT) return 0;
    TLineOfActionNode* node = static_cast<TLineOfActionNode*>(user);
    if (node->m_cacheLengths)
    {
        auto it = node->m_lengthCache.find(frame);
        if (it != node->m_lengthCache.end()) { values[OZ_LOA_C_LENGTH] = it->second; return 1; }
    }
    double length = 0.0;
    if (!node->curvesLengthAtFrame(frame, length)) return 0;   // refused: sample absent
    if (node->m_cacheLengths)
    {
        if (node->m_lengthCache.size() > 100000) node->m_lengthCache.clear();
        node->m_lengthCache[frame] = length;
    }
    values[OZ_LOA_C_LENGTH] = length;
    return 1;
}

void TLineOfActionNode::onAboutToDelete(MObject& node, MDGModifier& modifier, void* clientData)
{
    if (MFileIO::isReadingFile() || MFileIO::isNewingFile() || MFileIO::isOpeningFile()) return;
    // Numeric plugs (rest shape weights, oExcitation wired by hand): back to their default
    oz_delete_reset::onAboutToDelete(node, modifier, clientData);
    // Fibers: an invalid LineOfActionData (no line of action) replaces the last data
    MPlugArray dsts;
    MPlug(node, aOutData).connectedTo(dsts, false, true);
    for (unsigned int d = 0; d < dsts.length(); ++d)
    {
        MFnPluginData fnData;
        MStatus st;
        MObject empty = fnData.create(LineOfActionData::kTypeId, &st);   // valid = false
        if (!st) continue;
        modifier.disconnect(MPlug(node, aOutData), dsts[d]);
        modifier.newPlugValue(dsts[d], empty);
    }
}

// setAttr on mode (also on file read and undo) refreshes the channel box
void TLineOfActionNode::onAttributeChanged(MNodeMessage::AttributeMessage msg, MPlug& plug, MPlug&, void*)
{
    if ((msg & MNodeMessage::kAttributeSet) && plug.attribute() == aMode)
        applyMode(plug.node());
}

void TLineOfActionNode::applyMode(const MObject& node)
{
    const bool ratio = MPlug(node, aMode).asShort() == 1;
    const MObject standardOnly[] = {aPosSensitivity, aStretchBias};
    const MObject ratioOnly[]    = {aRestExcitation, aFullExcitationRatio, aZeroExcitationRatio};
    for (const MObject& a : standardOnly) { MPlug p(node, a); p.setKeyable(!ratio); p.setChannelBox(false); }
    for (const MObject& a : ratioOnly)    { MPlug p(node, a); p.setKeyable(ratio);  p.setChannelBox(false); }
    // Only Ratio can predict the saturation length (Standard depends on the DLL gain)
    MPlug(node, aOutFullLength).setChannelBox(ratio);
}

void TLineOfActionNode::warnCurvesRefused()
{
    if (m_curvesWarned) return;
    m_curvesWarned = true;
    MGlobal::displayWarning(MString("tLineOfAction ") + name()
                            + ": the OzSim.dll curve length is unavailable or refused a curve, no line of action");
}

bool TLineOfActionNode::curvesLengthAtFrame(int frame, double& out)
{
    // Total world-space curve length (cm) at that frame. The context variables are named: a temporary would parse as a
    // function declaration (MDGContextGuard guard(MDGContext(t))).
    const MDGContext ctxAt(MTime((double)frame, MTime::uiUnit()));
    const MDGContextGuard guardAt(ctxAt);
    out = 0.0;
    CurveList list;
    MPlug curves(thisMObject(), aCurves);
    // evaluateNumElements: numElements() is 0 for a connected array the datablock has not filled yet (file just opened)
    const unsigned int n = curves.evaluateNumElements();
    for (unsigned int i = 0; i < n; ++i)
    {
        const MObject curveObj = curves.elementByPhysicalIndex(i).asMObject();
        if (curveObj.isNull() || !curveObj.hasFn(MFn::kNurbsCurveData)) continue;
        if (!list.add(curveObj))
        {
            warnCurvesRefused();
            return false;
        }
    }
    if (!list.total(out))
    {
        warnCurvesRefused();
        out = 0.0;
        return false;
    }
    return true;
}

MStatus TLineOfActionNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug != aOutLength && plug != aOutData && plug != aOutExcitation && plug != aOutCurveLength
        && plug != aOutRestLength && plug != aOutZeroLength && plug != aOutFullLength)
        return MS::kUnknownParameter;

    // Solver params: frame, start frame, world scale
    int   curFrame = 0, startFrame = 1;
    float worldScale = 0.01f;
    {
        MObject spObj = data.inputValue(aSolverParams).data();
        if (!spObj.isNull() && spObj.apiType() == MFn::kPluginData)
        {
            MFnPluginData fnSp(spObj);
            const SolverParamData* spd = static_cast<const SolverParamData*>(fnSp.data());
            if (spd)
            {
                curFrame   = spd->params.current_frame;
                startFrame = spd->params.start_frame;
                worldScale = spd->params.world_scale;
            }
        }
    }
    const bool quasiStatic = data.inputValue(aIntegrator).asInt() == 3;

    // Total length of the world-space curves (cm): the raw input of the law
    double lengthUi = 0.0;
    bool curvesOk = true;
    {
        CurveList list;
        MArrayDataHandle curvesH = data.inputArrayValue(aCurves);
        const unsigned int n = curvesH.elementCount();
        for (unsigned int i = 0; i < n; ++i)
        {
            curvesH.jumpToArrayElement(i);
            MObject curveObj = curvesH.inputValue().asNurbsCurve();
            if (curveObj.isNull()) continue;
            if (!list.add(curveObj)) { curvesOk = false; break; }
        }
        if (curvesOk && !list.total(lengthUi)) curvesOk = false;
        if (!curvesOk)
        {
            warnCurvesRefused();
            lengthUi = 0.0;
        }
    }

    // The law and its state (L0, previous frames) live in OzSim.dll (oz_tool_*, OZ_TOOL_LINE_OF_ACTION)
    double settings[OZ_LOA_S_COUNT];
    settings[OZ_LOA_S_MAX_EXCITATION]  = (double)data.inputValue(aMaxExcitation).asFloat();
    settings[OZ_LOA_S_STRETCH_BIAS]    = (double)data.inputValue(aStretchBias).asFloat();
    settings[OZ_LOA_S_POS_SENSITIVITY] = (double)data.inputValue(aPosSensitivity).asFloat();
    settings[OZ_LOA_S_VEL_SENSITIVITY] = (double)data.inputValue(aVelSensitivity).asFloat();
    settings[OZ_LOA_S_ACC_SENSITIVITY] = (double)data.inputValue(aAccSensitivity).asFloat();
    settings[OZ_LOA_S_MODE]            = (double)data.inputValue(aMode).asShort();
    settings[OZ_LOA_S_REST_EXCITATION] = (double)data.inputValue(aRestExcitation).asFloat();
    settings[OZ_LOA_S_FULL_RATIO]      = (double)data.inputValue(aFullExcitationRatio).asFloat();
    settings[OZ_LOA_S_ZERO_RATIO]      = (double)data.inputValue(aZeroExcitationRatio).asFloat();
    settings[OZ_LOA_S_OUTPUT_MIN]      = (double)data.inputValue(aOutputMin).asFloat();
    settings[OZ_LOA_S_OUTPUT_MAX]      = (double)data.inputValue(aOutputMax).asFloat();
    settings[OZ_LOA_S_WORLD_SCALE]     = (double)worldScale;
    settings[OZ_LOA_S_QUASI_STATIC]    = quasiStatic ? 1.0 : 0.0;
    settings[OZ_LOA_S_ANTICIPATION]      = (double)data.inputValue(aAnticipation).asFloat();
    settings[OZ_LOA_S_ACTIVATION_TIME]   = (double)data.inputValue(aActivationTime).asFloat();
    settings[OZ_LOA_S_DEACTIVATION_TIME] = (double)data.inputValue(aDeactivationTime).asFloat();
    settings[OZ_LOA_S_SMOOTH_SUBSTEPS]   = data.inputValue(aSmoothSubsteps).asBool() ? 1.0 : 0.0;
    settings[OZ_LOA_S_RELEASE_ANTICIPATION] = (double)data.inputValue(aReleaseAnticipation).asFloat();

    // The shaping reads the neighbouring frames: their lengths are kept while it is on (sampleLength). The kept length of the
    // current frame must be the fresh one, else the animation changed and every kept length is dropped; the start frame starts over.
    m_cacheLengths = curvesOk && (settings[OZ_LOA_S_ANTICIPATION] > 0.0 || settings[OZ_LOA_S_RELEASE_ANTICIPATION] > 0.0
                                  || settings[OZ_LOA_S_ACTIVATION_TIME] > 0.0
                                  || settings[OZ_LOA_S_DEACTIVATION_TIME] > 0.0 || settings[OZ_LOA_S_SMOOTH_SUBSTEPS] != 0.0);
    if (!m_cacheLengths || curFrame <= startFrame)
        m_lengthCache.clear();
    if (m_cacheLengths)
    {
        auto it = m_lengthCache.find(curFrame);
        if (it != m_lengthCache.end() && it->second != lengthUi) m_lengthCache.clear();
        m_lengthCache[curFrame] = lengthUi;
    }

    OzToolInput in = {};
    in.kind              = OZ_TOOL_LINE_OF_ACTION;
    in.struct_size       = (int32_t)sizeof(OzToolInput);
    in.frame             = curFrame;
    in.start_frame       = startFrame;
    in.time              = (double)curFrame;
    in.frame_seconds     = MTime(1.0, MTime::uiUnit()).asUnits(MTime::kSeconds);
    in.frames_per_second = MTime(1.0, MTime::kSeconds).as(MTime::uiUnit());
    in.settings          = settings;
    in.n_settings        = OZ_LOA_S_COUNT;
    in.current_valid     = 1;
    in.current           = &lengthUi;
    in.n_current         = OZ_LOA_C_COUNT;
    in.sample            = sampleLength;
    in.sample_user       = this;

    double v[OZ_LOA_V_COUNT] = {0.0};
    bool valid = false;
    // A refused curve list is not a length 0 (Standard mode would saturate): no evaluation, no line of action (valid = false)
    if (curvesOk && !m_tool && oz_sim_loader::is_loaded()) m_tool = oz_sim_loader::tool_create(OZ_TOOL_LINE_OF_ACTION);
    OzToolOutput res = {};
    if (!curvesOk)
    {
        // outputs of the "tool unavailable" branch: valid = false, values 0
    }
    else if (m_tool && oz_sim_loader::tool_evaluate(m_tool, &in, &res) == OZ_SIM_OK && res.n_values >= OZ_LOA_V_COUNT)
    {
        for (int i = 0; i < OZ_LOA_V_COUNT; ++i) v[i] = res.values[i];
        valid = res.valid != 0;
        if (res.flags & OZ_LOA_F_FULL_RATIO_ONE)
        {
            static bool s_warnedRatio = false;
            if (!s_warnedRatio)
            {
                s_warnedRatio = true;
                MGlobal::displayWarning(MString("tLineOfAction ") + name()
                                        + ": fullExcitationRatio = 1 is invalid, e_pos = restExcitation");
            }
        }
    }
    else if (!m_toolWarned)
    {
        m_toolWarned = true;
        MGlobal::displayWarning(MString("tLineOfAction ") + name()
                                + ": the OzSim.dll control tool is unavailable or refused the input, excitation 0");
    }

    MStatus pdStatus;
    MFnPluginData fnOut;
    MObject outObj = fnOut.create(LineOfActionData::kTypeId, &pdStatus);
    CHECK_MSTATUS_AND_RETURN_IT(pdStatus);
    LineOfActionData* out = static_cast<LineOfActionData*>(fnOut.data());
    out->valid          = valid;
    out->raw            = (float)v[OZ_LOA_V_RAW];
    out->max_excitation = (float)settings[OZ_LOA_S_MAX_EXCITATION];
    out->length_m       = (float)v[OZ_LOA_V_LENGTH_M];
    out->rest_length_m  = (float)v[OZ_LOA_V_REST_LENGTH_M];
    out->mode           = (int)settings[OZ_LOA_S_MODE];
    out->pos_excitation = (float)v[OZ_LOA_V_POS_EXCITATION];   // not clamped, the DLL clamps after adding the dynamic terms
    out->dyn_raw        = (float)v[OZ_LOA_V_DYN_RAW];
    out->output_min     = (float)settings[OZ_LOA_S_OUTPUT_MIN];
    out->output_max     = (float)settings[OZ_LOA_S_OUTPUT_MAX];
    out->substep        = v[OZ_LOA_V_SUBSTEP] != 0.0 ? 1 : 0;
    for (int i = 0; i < 9; ++i) out->hermite[i] = out->substep ? (float)v[OZ_LOA_V_PREV_RAW + i] : 0.f;

    data.outputValue(aOutData).setMPxData(out);
    data.setClean(aOutData);
    data.outputValue(aOutExcitation).setFloat((float)v[OZ_LOA_V_EXCITATION]);
    data.setClean(aOutExcitation);
    data.outputValue(aOutLength).setFloat((float)v[OZ_LOA_V_LENGTH_M]);
    data.setClean(aOutLength);
    data.outputValue(aOutCurveLength).setFloat((float)v[OZ_LOA_V_LENGTH]);
    data.setClean(aOutCurveLength);
    data.outputValue(aOutRestLength).setFloat((float)v[OZ_LOA_V_REST_LENGTH]);
    data.setClean(aOutRestLength);
    data.outputValue(aOutZeroLength).setFloat((float)v[OZ_LOA_V_ZERO_LENGTH]);
    data.setClean(aOutZeroLength);
    data.outputValue(aOutFullLength).setFloat((float)v[OZ_LOA_V_FULL_LENGTH]);
    data.setClean(aOutFullLength);
    return MS::kSuccess;
}

MStatus TLineOfActionNode::initialize()
{
    MFnNumericAttribute fnNum;
    MFnEnumAttribute    fnEnum;
    MFnTypedAttribute   fnTyped;
    MStatus             status;

    aMaxExcitation = fnNum.create("maxExcitation", "laME", MFnNumericData::kFloat, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMaxExcitation));

    aStretchBias = fnNum.create("stretchBias", "laSb", MFnNumericData::kFloat, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aStretchBias));

    aPosSensitivity = fnNum.create("posSensitivity", "laPS", MFnNumericData::kFloat, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aPosSensitivity));

    aVelSensitivity = fnNum.create("velSensitivity", "laVS", MFnNumericData::kFloat, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aVelSensitivity));

    aAccSensitivity = fnNum.create("accSensitivity", "laAS", MFnNumericData::kFloat, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAccSensitivity));

    // Standard = reference law, Ratio = excitation as a function of rho = L / L0
    aMode = fnEnum.create("mode", "laMo", 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnEnum.addField("Standard", 0);
    fnEnum.addField("Ratio", 1);
    fnEnum.setStorable(true); fnEnum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMode));

    aRestExcitation = fnNum.create("restExcitation", "laRE", MFnNumericData::kFloat, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aRestExcitation));

    aZeroExcitationRatio = fnNum.create("zeroExcitationRatio", "laZR", MFnNumericData::kFloat, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aZeroExcitationRatio));

    aFullExcitationRatio = fnNum.create("fullExcitationRatio", "laFR", MFnNumericData::kFloat, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aFullExcitationRatio));

    // setRange of the [0, 1] output (oExcitation and the fiber excitation), both modes: 0 -> outputMin, 1 -> outputMax
    aOutputMin = fnNum.create("outputMin", "laOMn", MFnNumericData::kFloat, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutputMin));

    aOutputMax = fnNum.create("outputMax", "laOMx", MFnNumericData::kFloat, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setMax(1.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutputMax));

    // Shaping of the drive (docs/theory/fibers.rst, "Anticipation"): the muscle contracts before the curve shortens and relaxes
    // after it lengthens. Frames; all 0 = the law without shaping.
    aAnticipation = fnNum.create("anticipation", "laAn", MFnNumericData::kFloat, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setSoftMax(6.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAnticipation));

    // The release leads as the contraction does: the muscle relaxes releaseAnticipation frames before the curve lengthens
    aReleaseAnticipation = fnNum.create("releaseAnticipation", "laRA", MFnNumericData::kFloat, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setSoftMax(6.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aReleaseAnticipation));

    aActivationTime = fnNum.create("activationTime", "laAT", MFnNumericData::kFloat, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setSoftMax(4.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aActivationTime));

    aDeactivationTime = fnNum.create("deactivationTime", "laDT", MFnNumericData::kFloat, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setMin(0.0); fnNum.setSoftMax(8.0);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aDeactivationTime));

    aSmoothSubsteps = fnNum.create("smoothSubsteps", "laSS", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSmoothSubsteps));

    aCurves = fnTyped.create("curves", "cRv", MFnData::kNurbsCurve, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setArray(true);
    fnTyped.setStorable(false); fnTyped.setWritable(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCurves));

    aSolverParams = fnTyped.create("iSolverParams", "isp", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aSolverParams));

    aIntegrator = fnNum.create("iIntegrator", "iInt", MFnNumericData::kInt, 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(false); fnNum.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aIntegrator));

    aOutLength = fnNum.create("oLength", "oLen", MFnNumericData::kFloat, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(false); fnNum.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutLength));

    aOutData = fnTyped.create("oLineOfActionData", "oLoAd", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(false); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutData));

    // Generic scalar output in [0, 1] (plug into any weight: tRestShape, future drivers)
    aOutExcitation = fnNum.create("oExcitation", "oEx", MFnNumericData::kFloat, 0.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(false); fnNum.setWritable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutExcitation));

    // Read-only lengths shown in the channelBox (not writable, so not editable)
    struct DisplayAttr { MObject* obj; const char* name; const char* shortName; const char* nice; };
    DisplayAttr displays[] = {
        {&aOutCurveLength, "oCurveLength",          "oCLen", "Curve Length"},
        {&aOutRestLength,  "oRestLength",           "oRLen", "Rest Length"},
        {&aOutZeroLength,  "oZeroExcitationLength", "oZLen", "Zero Excitation Length"},
        {&aOutFullLength,  "oFullExcitationLength", "oFLen", "Full Excitation Length"},
    };
    for (auto& d : displays)
    {
        *d.obj = fnNum.create(d.name, d.shortName, MFnNumericData::kFloat, 0.0, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        // writable only because the channel box hides non-writable attributes; locked in postConstructor
        fnNum.setStorable(false); fnNum.setWritable(true); fnNum.setKeyable(false);
        fnNum.setChannelBox(true);
        fnNum.setNiceNameOverride(d.nice);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(*d.obj));
    }

    MObject inputs[] = {aMaxExcitation, aStretchBias, aPosSensitivity, aVelSensitivity, aAccSensitivity,
                        aMode, aRestExcitation, aFullExcitationRatio, aZeroExcitationRatio, aOutputMin, aOutputMax,
                        aAnticipation, aReleaseAnticipation, aActivationTime, aDeactivationTime, aSmoothSubsteps,
                        aCurves, aSolverParams, aIntegrator};
    for (auto& in : inputs)
    {
        attributeAffects(in, aOutLength);
        attributeAffects(in, aOutData);
        attributeAffects(in, aOutExcitation);
        for (auto& d : displays)
            attributeAffects(in, *d.obj);
    }
    return MS::kSuccess;
}
