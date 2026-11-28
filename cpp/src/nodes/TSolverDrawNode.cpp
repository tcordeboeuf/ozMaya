#include "TSolverDrawNode.h"
#include "OzLocatorChannels.h"
#include "DrawOutputData.h"
#include "FEMLog.h"

#include <maya/MFnTypedAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MRampAttribute.h>
#include <maya/MFloatArray.h>
#include <maya/MIntArray.h>
#include <maya/MColorArray.h>
#include <maya/MPlug.h>
#include <maya/MFnPluginData.h>
#include <maya/MDataBlock.h>
#include <maya/MDataHandle.h>
#include <maya/MGlobal.h>
#include <maya/MPlugArray.h>
#include <maya/MDagPath.h>
#include <maya/MFnDagNode.h>
#include <maya/MViewport2Renderer.h>
#include <maya/MHWGeometryUtilities.h>
#include <maya/MEventMessage.h>
#include <maya/MMessage.h>
#include <maya/MCallbackIdArray.h>
#include <maya/MFileIO.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MFnDependencyNode.h>

#include <set>

MTypeId TSolverDrawNode::typeId   = MTypeId(0x0012770B);
MString TSolverDrawNode::typeName = "tSolverDraw";

MObject TSolverDrawNode::aInDraw;
MObject TSolverDrawNode::aShowTets;
MObject TSolverDrawNode::aShowAttachments;
MObject TSolverDrawNode::aShowBones;
MObject TSolverDrawNode::aShowCollisions;
MObject TSolverDrawNode::aShowFibers;
MObject TSolverDrawNode::aShowRivets;
MObject TSolverDrawNode::aShowCuts;
MObject TSolverDrawNode::aDrawInFront;
MObject TSolverDrawNode::aCutColor;
MObject TSolverDrawNode::aShowAxes;
MObject TSolverDrawNode::aAxisLength;
MObject TSolverDrawNode::aDrawThickness;
MObject TSolverDrawNode::aAttachmentsAlwaysVisible;
MObject TSolverDrawNode::aAttachmentsByProximity;
MObject TSolverDrawNode::aProximityRadius;
MObject TSolverDrawNode::aEditorShow;
MObject TSolverDrawNode::aEditorHide;
MObject TSolverDrawNode::aMapHighlight;
MObject TSolverDrawNode::aMapHighlightColor;

// Live tSolverDraw nodes (proximity redraw)
static std::set<TSolverDrawNode*> s_instances;MObject TSolverDrawNode::aTetColor,         TSolverDrawNode::aTetAlpha;
MObject TSolverDrawNode::aBoneColor,        TSolverDrawNode::aBoneAlpha;
MObject TSolverDrawNode::aBoneEdgeColor,    TSolverDrawNode::aBoneEdgeAlpha;
MObject TSolverDrawNode::aRivetColor;
MObject TSolverDrawNode::aAttachmentFixedColor;
MObject TSolverDrawNode::aAttachmentSlidingColor;
MObject TSolverDrawNode::aAttachmentOffColor;
MObject TSolverDrawNode::aCollisionBoneColor;
MObject TSolverDrawNode::aCollisionTissueColor;
MObject TSolverDrawNode::aFiberInColor;
MObject TSolverDrawNode::aFiberOutColor;
MObject TSolverDrawNode::aFiberOffColor;
MObject TSolverDrawNode::aFatInnerColor;
MObject TSolverDrawNode::aFatOuterColor;
MObject TSolverDrawNode::aFatClippedColor;
MObject TSolverDrawNode::aMuscleFiberColorRamp;
MObject TSolverDrawNode::aFiberRestColorRamp;
MObject TSolverDrawNode::aAttachmentColorRamp;
MObject TSolverDrawNode::aAttachmentColorMode;
MObject TSolverDrawNode::aCollisionColorRamp;
MObject TSolverDrawNode::aCollisionColorMode;
MObject TSolverDrawNode::aMaxVisualStretch;
MObject TSolverDrawNode::aOutDummy;

void* TSolverDrawNode::creator() { return new TSolverDrawNode(); }

// Default entries of a colour ramp, created only when the ramp is empty (a ramp loaded from a scene keeps its own)
static void setDefaultRamp(const MObject& node, const MObject& rampAttr,
                           const float* positions, const float (*rgb)[3], int n)
{
    MStatus st;
    MRampAttribute ramp(MPlug(node, rampAttr), &st);
    if (st != MS::kSuccess || ramp.getNumEntries() > 0) return;
    MFloatArray pos;
    MColorArray cols;
    MIntArray   interps;
    for (int i = 0; i < n; ++i)
    {
        pos.append(positions[i]);
        cols.append(MColor(rgb[i][0], rgb[i][1], rgb[i][2]));
        interps.append(MRampAttribute::kLinear);
    }
    ramp.addEntries(pos, cols, interps);
}

// Default ramps = the historical look (empty ramps only)
static void setDefaultRamps(const MObject& self)
{
    {   // fibers, activation 0 (grey) -> 0.5 (yellow) -> 1 (red)
        const float pos[3] = {0.f, 0.5f, 1.f};
        const float rgb[3][3] = {{0.5f, 0.5f, 0.5f}, {1.f, 0.9f, 0.1f}, {1.f, 0.f, 0.f}};
        setDefaultRamp(self, TSolverDrawNode::aMuscleFiberColorRamp, pos, rgb, 3);
    }
    {   // pre-contracted fibers, below the tone (blue) -> tone (grey) -> above the tone (red)
        const float pos[3] = {0.f, 0.5f, 1.f};
        const float rgb[3][3] = {{0.f, 0.4f, 1.f}, {0.4f, 0.4f, 0.4f}, {1.f, 0.f, 0.f}};
        setDefaultRamp(self, TSolverDrawNode::aFiberRestColorRamp, pos, rgb, 3);
    }
    {   // attachments / collisions: blue -> red
        const float pos[2] = {0.f, 1.f};
        const float rgb[2][3] = {{0.1f, 0.4f, 1.f}, {1.f, 0.1f, 0.1f}};
        setDefaultRamp(self, TSolverDrawNode::aAttachmentColorRamp, pos, rgb, 2);
        setDefaultRamp(self, TSolverDrawNode::aCollisionColorRamp,  pos, rgb, 2);
    }
}

TSolverDrawNode::~TSolverDrawNode()
{
    s_instances.erase(this);
    MMessage::removeCallbacks(m_callbacks);
}

void TSolverDrawNode::refreshProximityDraws()
{
    for (TSolverDrawNode* node : s_instances)
    {
        const MObject obj = node->thisMObject();
        if (MPlug(obj, aShowAttachments).asBool() && MPlug(obj, aAttachmentsByProximity).asBool())
            MHWRender::MRenderer::setGeometryDrawDirty(obj);
    }
}

void TSolverDrawNode::postConstructor()
{
    oz_locator_channels::hideLocalTransform(thisMObject());
    s_instances.insert(this);
    MStatus status;
    MCallbackId id = MEventMessage::addEventCallback(
        "SelectionChanged", selectionChangedCB, this, &status);
    if (status == MS::kSuccess)
        m_callbacks.append(id);

    // While a file is read the ramps are still empty here and the scene's entries come afterwards: defaults added now
    // would survive as extra entries. fillEmptyRamps() runs after the read for the ramps the file left empty.
    if (!MFileIO::isReadingFile())
        setDefaultRamps(thisMObject());
}

void TSolverDrawNode::fillEmptyRamps()
{
    for (MItDependencyNodes it(MFn::kPluginLocatorNode); !it.isDone(); it.next())
    {
        MObject node = it.thisNode();
        if (MFnDependencyNode(node).typeId() == typeId)
            setDefaultRamps(node);
    }
}

void TSolverDrawNode::selectionChangedCB(void* clientData)
{
    TSolverDrawNode* self = static_cast<TSolverDrawNode*>(clientData);
    if (!self) return;
    MHWRender::MRenderer::setGeometryDrawDirty(self->thisMObject());
}

MStatus TSolverDrawNode::setDependentsDirty(const MPlug& plug, MPlugArray& plugArray)
{
    // Every display attribute (visibility, colours, ramp entries, modes) redraws
    if (plug != aOutDummy)
        MHWRender::MRenderer::setGeometryDrawDirty(thisMObject());
    // The solver axes are drawn by the solver shape (source of iDraw) with showAxes / axisLength / drawThickness
    if (plug == aShowAxes || plug == aAxisLength || plug == aDrawThickness)
    {
        MPlugArray src;
        MPlug(thisMObject(), aInDraw).connectedTo(src, true, false);
        if (src.length() > 0) MHWRender::MRenderer::setGeometryDrawDirty(src[0].node());
    }
    return MPxLocatorNode::setDependentsDirty(plug, plugArray);
}

MStatus TSolverDrawNode::compute(const MPlug& plug, MDataBlock& data)
{
    if (plug != aOutDummy)
        return MS::kUnknownParameter;

    data.inputValue(aInDraw);

    data.outputValue(aOutDummy).setInt(0);
    data.setClean(aOutDummy);
    return MS::kSuccess;
}

MStatus TSolverDrawNode::initialize()
{
    MFnTypedAttribute   fnTyped;
    MFnNumericAttribute fnNum;
    MStatus             status;

    aInDraw = fnTyped.create("iDraw", "iDrw", MFnData::kPlugin, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setWritable(true); fnTyped.setKeyable(false);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aInDraw));

    // Visibility toggles: shown in the channel box, not keyable
    aShowTets = fnNum.create("showTets", "shTt", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aShowTets));

    aShowAttachments = fnNum.create("showAttachments", "shAt", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aShowAttachments));

    aShowBones = fnNum.create("showBones", "shBn", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aShowBones));

    aShowCollisions = fnNum.create("showCollisions", "shCl", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aShowCollisions));

    aShowFibers = fnNum.create("showFibers", "shFb", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aShowFibers));

    aShowRivets = fnNum.create("showRivets", "shRv", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aShowRivets));

    aShowCuts = fnNum.create("showCuts", "shCu", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aShowCuts));

    aDrawInFront = fnNum.create("drawInFront", "dInF", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aDrawInFront));

    aShowAxes = fnNum.create("showAxes", "shAx", MFnNumericData::kBoolean, true, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aShowAxes));

    // Axis length in solver units, drawn through the solver transform matrix: 1 = one solver unit, as the reference solver axes
    // (solver transform scaled 100 -> 100 cm axes, scaled 50 -> 50 cm); a multiplier of that unit otherwise
    aAxisLength = fnNum.create("axisLength", "axLn", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true); fnNum.setMin(0.0);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAxisLength));

    // Thicker draw: multiplier on every line width and point size (1 = the historical widths)
    aDrawThickness = fnNum.create("drawThickness", "drTk", MFnNumericData::kFloat, 1.2f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    fnNum.setMin(0.1); fnNum.setSoftMax(10.0);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aDrawThickness));

    // Attachments shown whatever the selection (all / near the mouse cursor), pickable: a click selects the tAttachment
    aAttachmentsAlwaysVisible = fnNum.create("attachmentsAlwaysVisible", "atAv", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAttachmentsAlwaysVisible));

    aAttachmentsByProximity = fnNum.create("attachmentsByProximity", "atBp", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAttachmentsByProximity));

    // Screen radius of the proximity display, pixels (Beast guides: 40)
    aProximityRadius = fnNum.create("proximityRadius", "prRd", MFnNumericData::kFloat, 40.0f, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true);
    fnNum.setMin(1.0); fnNum.setSoftMax(300.0);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aProximityRadius));

    // The state of the Oz Editor: neither saved nor shown
    aEditorShow = fnTyped.create("editorShow", "edSh", MFnData::kString, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setKeyable(false); fnTyped.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aEditorShow));
    aMapHighlight = fnTyped.create("mapHighlight", "mpHl", MFnData::kString, MObject::kNullObj, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnTyped.setStorable(false); fnTyped.setKeyable(false); fnTyped.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMapHighlight));
    aEditorHide = fnNum.create("editorHide", "edHd", MFnNumericData::kBoolean, false, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(false); fnNum.setKeyable(false); fnNum.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aEditorHide));

    // Colour helpers (defaults = the historical hard-coded colours)
    auto addColor = [&](MObject& attr, const char* longName, const char* shortName, float r, float g, float b) -> MStatus
    {
        MStatus st;
        attr = fnNum.createColor(longName, shortName, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setDefault(r, g, b);
        fnNum.setStorable(true); fnNum.setKeyable(false);
        return addAttribute(attr);
    };
    auto addAlpha = [&](MObject& attr, const char* longName, const char* shortName, float a) -> MStatus
    {
        MStatus st;
        attr = fnNum.create(longName, shortName, MFnNumericData::kFloat, a, &st);
        CHECK_MSTATUS_AND_RETURN_IT(st);
        fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setMin(0.0); fnNum.setMax(1.0);
        return addAttribute(attr);
    };
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aTetColor,      "tetColor",      "ttCl", 0.2f, 0.8f, 1.f));
    CHECK_MSTATUS_AND_RETURN_IT(addAlpha(aTetAlpha,      "tetAlpha",      "ttAl", 0.7f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aCutColor,      "cutColor",      "cuCl", 1.f, 0.2f, 0.6f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aBoneColor,     "boneColor",     "bnCl", 0.8f, 0.8f, 0.8f));
    CHECK_MSTATUS_AND_RETURN_IT(addAlpha(aBoneAlpha,     "boneAlpha",     "bnAl", 0.25f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aBoneEdgeColor, "boneEdgeColor", "beCl", 1.f, 1.f, 1.f));
    CHECK_MSTATUS_AND_RETURN_IT(addAlpha(aBoneEdgeAlpha, "boneEdgeAlpha", "beAl", 0.5f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aRivetColor,    "rivetColor",    "rvCl", 1.f, 0.1f, 0.1f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aAttachmentFixedColor,   "attachmentFixedColor",   "afCl", 1.f, 0.1f, 0.1f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aAttachmentSlidingColor, "attachmentSlidingColor", "asCl", 0.1f, 0.4f, 1.f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aAttachmentOffColor,     "attachmentOffColor",     "aoCl", 0.4f, 0.4f, 0.4f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aCollisionBoneColor,     "collisionBoneColor",     "cbCl", 1.f, 0.55f, 0.f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aCollisionTissueColor,   "collisionTissueColor",   "ctCl", 0.6f, 1.f, 0.2f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aFiberInColor,  "fiberInColor",  "fiCl", 0.1f, 0.4f, 1.f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aFiberOutColor, "fiberOutColor", "foCl", 1.f, 0.9f, 0.1f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aFiberOffColor, "fiberOffColor", "fxCl", 0.4f, 0.4f, 0.4f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aMapHighlightColor, "mapHighlightColor", "mhCl", 0.8f, 0.3f, 0.3f));
    // fatInnerColor: never drawn, removed. Kept hidden and not storable so that a scene saved with it still loads without error
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aFatInnerColor,   "fatInnerColor",   "ftiCl", 1.f, 0.35f, 0.1f));
    {
        MFnAttribute fnLegacy(aFatInnerColor);
        fnLegacy.setHidden(true);
        fnLegacy.setStorable(false);
    }
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aFatOuterColor,   "fatOuterColor",   "ftoCl", 1.f, 0.85f, 0.3f));
    CHECK_MSTATUS_AND_RETURN_IT(addColor(aFatClippedColor, "fatClippedColor", "ftcCl", 0.35f, 0.35f, 0.35f));

    // Ramps (entries are created in postConstructor when empty)
    {
        MRampAttribute fnRamp;
        aMuscleFiberColorRamp = fnRamp.createColorRamp("muscleFiberColorRamp", "mfCr", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMuscleFiberColorRamp));
        aFiberRestColorRamp = fnRamp.createColorRamp("fiberRestColorRamp", "frCr", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aFiberRestColorRamp));
        aAttachmentColorRamp = fnRamp.createColorRamp("attachmentColorRamp", "atCr", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAttachmentColorRamp));
        aCollisionColorRamp = fnRamp.createColorRamp("collisionColorRamp", "clCr", &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollisionColorRamp));
    }
    {
        MFnEnumAttribute fnEnum;
        aAttachmentColorMode = fnEnum.create("attachmentColorMode", "atCm", 0, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnEnum.addField("By type", 0);
        fnEnum.addField("By stretch", 1);
        fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aAttachmentColorMode));

        aCollisionColorMode = fnEnum.create("collisionColorMode", "clCm", 0, &status);
        CHECK_MSTATUS_AND_RETURN_IT(status);
        fnEnum.addField("By type", 0);
        fnEnum.addField("By length", 1);
        fnEnum.setStorable(true); fnEnum.setKeyable(false); fnEnum.setChannelBox(true);
        CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aCollisionColorMode));
    }
    aMaxVisualStretch = fnNum.create("maxVisualStretch", "mvSt", MFnNumericData::kDouble, 1.0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(true); fnNum.setKeyable(false); fnNum.setChannelBox(true); fnNum.setMin(1e-6);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aMaxVisualStretch));

    aOutDummy = fnNum.create("outDummy", "oDm", MFnNumericData::kInt, 0, &status);
    CHECK_MSTATUS_AND_RETURN_IT(status);
    fnNum.setStorable(false); fnNum.setWritable(false); fnNum.setHidden(true);
    CHECK_MSTATUS_AND_RETURN_IT(addAttribute(aOutDummy));

    attributeAffects(aInDraw, aOutDummy);

    return MS::kSuccess;
}
