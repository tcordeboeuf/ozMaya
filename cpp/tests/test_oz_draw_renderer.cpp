// test_oz_draw_renderer - OzSim oracle: the ORIGINAL
// TSolverDrawOverride::addUIDrawables of commit 4d5f752 (copied verbatim below, only its signature became a free function)
// against the new VP2 host oz_draw_vp2::addUIDrawables (cpp/maya/src/draw/TSolverDrawVP2.cpp compiled in as is, after
// toNew(OldDrawData), the walk settings being the single OzDrawStyle of the host) which walks sections 1-5 through oz_draw::walk (OzDrawRenderer.h).
// Compiled against the REAL Maya devkit headers with the plugin's defines and flags, OPENMAYA_DLL / OPENMAYARENDER_DLL
// defined so that every exported symbol the two draws reach is defined here as a stub, without the Maya libraries:
//   - MUIDrawManager: a recorder (beginDrawable / endDrawable / setColor / setLineWidth / setPointSize / mesh, in bits),
//   - MPointArray / MColorArray: real array semantics (setLength, operator[], append, length, copies),
//   - MColor destructor, MUserData, MMatrix (constructors, identity) and MPoint * MMatrix (same stub on both sides).
// The inline functions of the headers (MPoint +/-/*, MVector::length, MColor constructors) are the devkit's.
// The two call streams are compared bit for bit on random draws (seeded) and fixed cases; then walk + OzDrawRecorder
// (OzDrawRecorder.h) must give, for sections 1-5, the same stream as the matching part of the VP2 stream.
// Proves the call stream, not the rendering. No Maya at runtime, no DLL.
// FROZEN REFERENCE (addUIDrawables of commit 4d5f752, copied verbatim below). When a correction of oz_sim_backlog section D changes the behaviour covered here, patch the reference
// with the same correction in the same commit (preferred), or retire this oracle only after a replacement detects every OZ_*_MUTATE of this file.
// Usage: test_oz_draw_renderer [cases] [--seed shift=0] | --long N    (default 2000 random cases)
#include "TSolverDrawVP2.h"
#include "TSolverDrawData.h"
#include "OzStrokeText.h"
#include "OzDrawRecorder.h"
#include "OzDrawSubset.h"

#include <maya/MColor.h>
#include <maya/MColorArray.h>
#include <maya/MMatrix.h>
#include <maya/MPoint.h>
#include <maya/MPointArray.h>
#include <maya/MUIDrawManager.h>
#include <maya/MUserData.h>
#include <maya/MVector.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

// =====================================================================================================================
// Recording MUIDrawManager: one event per call, every value as its bits
// =====================================================================================================================
struct VpEv
{
    enum Op { Begin, End, Color, LineWidth, PointSize, Mesh };
    int                   op = Begin;
    int                   a = 0;          // Begin: selectability; Mesh: primitive
    uint32_t              b = 0;          // Begin: selection name; Color / LineWidth / PointSize: bits of the floats
    uint32_t              c4[4] = {0, 0, 0, 0};
    std::vector<uint64_t> pts;            // Mesh: x y z w bits per point
    int                   flags = 0;      // Mesh: 1 normals, 2 colours, 4 index, 8 texcoord given
    std::vector<uint32_t> cols;           // Mesh: r g b a bits per colour

    bool operator==(const VpEv& o) const
    {
        return op == o.op && a == o.a && b == o.b && std::memcmp(c4, o.c4, sizeof c4) == 0 && pts == o.pts
               && flags == o.flags && cols == o.cols;
    }
    bool operator!=(const VpEv& o) const { return !(*this == o); }
};

struct VpLog
{
    std::vector<VpEv> ev;
};

static uint32_t fbits(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }
static uint64_t dbits(double d) { uint64_t u; std::memcpy(&u, &d, 8); return u; }
static float bitsf(uint32_t u) { float f; std::memcpy(&f, &u, 4); return f; }
static double bitsd(uint64_t u) { double d; std::memcpy(&d, &u, 8); return d; }

static const char* primName(int p)
{
    static const char* n[] = {"kPoints", "kLines", "kLineStrip", "kClosedLine", "kTriangles", "kTriStrip"};
    return p >= 0 && p < 6 ? n[p] : "?";
}

static std::string describe(const VpEv& e, size_t maxPts = 4)
{
    char buf[256];
    std::string s;
    switch (e.op)
    {
    case VpEv::Begin:
        std::snprintf(buf, sizeof buf, "beginDrawable(%s, %u)",
                      e.a == 0 ? "kNonSelectable" : e.a == 1 ? "kSelectable" : "kAutomatic", e.b);
        return buf;
    case VpEv::End: return "endDrawable()";
    case VpEv::Color:
        std::snprintf(buf, sizeof buf, "setColor(%.9g %.9g %.9g %.9g)", bitsf(e.c4[0]), bitsf(e.c4[1]), bitsf(e.c4[2]),
                      bitsf(e.c4[3]));
        return buf;
    case VpEv::LineWidth: std::snprintf(buf, sizeof buf, "setLineWidth(%.9g)", bitsf(e.b)); return buf;
    case VpEv::PointSize: std::snprintf(buf, sizeof buf, "setPointSize(%.9g)", bitsf(e.b)); return buf;
    case VpEv::Mesh:
    {
        const size_t n = e.pts.size() / 4;
        std::snprintf(buf, sizeof buf, "mesh(%s, %zu points, normals=%d colors=%zu index=%d texcoord=%d)", primName(e.a), n,
                      (e.flags & 1) ? 1 : 0, e.cols.size() / 4, (e.flags & 4) ? 1 : 0, (e.flags & 8) ? 1 : 0);
        s = buf;
        for (size_t i = 0; i < n && i < maxPts; ++i)
        {
            std::snprintf(buf, sizeof buf, "\n      p%zu = %.17g %.17g %.17g w %.17g", i, bitsd(e.pts[4 * i]),
                          bitsd(e.pts[4 * i + 1]), bitsd(e.pts[4 * i + 2]), bitsd(e.pts[4 * i + 3]));
            s += buf;
            if (4 * i + 3 < e.cols.size())
            {
                std::snprintf(buf, sizeof buf, "  rgba %.9g %.9g %.9g %.9g", bitsf(e.cols[4 * i]), bitsf(e.cols[4 * i + 1]),
                              bitsf(e.cols[4 * i + 2]), bitsf(e.cols[4 * i + 3]));
                s += buf;
            }
        }
        if (n > maxPts) s += "\n      ...";
        return s;
    }
    }
    return "?";
}

// First differing point / colour of two meshes (for the report)
static std::string meshDiff(const VpEv& a, const VpEv& b)
{
    if (a.op != VpEv::Mesh || b.op != VpEv::Mesh) return "";
    char buf[512];
    const size_t na = a.pts.size() / 4, nb = b.pts.size() / 4;
    for (size_t i = 0; i < na && i < nb; ++i)
        for (int k = 0; k < 4; ++k)
            if (a.pts[4 * i + k] != b.pts[4 * i + k])
            {
                std::snprintf(buf, sizeof buf, "    first point difference: point %zu comp %d old %.17g new %.17g", i, k,
                              bitsd(a.pts[4 * i + k]), bitsd(b.pts[4 * i + k]));
                return buf;
            }
    for (size_t i = 0; i < a.cols.size() && i < b.cols.size(); ++i)
        if (a.cols[i] != b.cols[i])
        {
            std::snprintf(buf, sizeof buf, "    first colour difference: colour %zu comp %zu old %.9g new %.9g", i / 4, i % 4,
                          bitsf(a.cols[i]), bitsf(b.cols[i]));
            return buf;
        }
    return "";
}

// ---- stubs of the exported Maya symbols (OPENMAYA_DLL / OPENMAYARENDER_DLL: dllexport, defined here) ----

// Never called: virtual and special members of the dllexport classes the headers pull in (MPxDrawOverride, MPxData,
// MFrameContext, MSceneRender...) are referenced by their vtables / implicit members once the classes are dllexport.
// Each one is aliased to a function that aborts (Maya 2026 devkit list; a new devkit may need a refresh of this list).
extern "C" void oz_maya_unexpected()
{
    std::printf("test_oz_draw_renderer: unexpected call of a Maya symbol without stub\n");
    std::fflush(stdout);
    std::abort();
}
#pragma comment(linker, "/alternatename:??1MFrameContext@MHWRender@OpenMaya20260000@Maya@Autodesk@@MEAA@XZ=oz_maya_unexpected")   // protected: virtual __cdecl MHWRender::MFrameContext::~MFrameContext(void)
#pragma comment(linker, "/alternatename:?invokeTheCallback@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@MEAAXAEAVMDrawContext@2345@PEAVMUserData@345@@Z=oz_maya_unexpected")   // protected: virtual void __cdecl MHWRender::MPxDrawOverride::invokeTheCallback(MHWRender::MDrawContext &,MUserData *)
#pragma comment(linker, "/alternatename:??0MDagPath@OpenMaya20260000@Maya@Autodesk@@QEAA@AEBV0123@@Z=oz_maya_unexpected")   // public: __cdecl MDagPath::MDagPath(MDagPath const &)
#pragma comment(linker, "/alternatename:??0MDagPath@OpenMaya20260000@Maya@Autodesk@@QEAA@XZ=oz_maya_unexpected")   // public: __cdecl MDagPath::MDagPath(void)
#pragma comment(linker, "/alternatename:??1MDagPathArray@OpenMaya20260000@Maya@Autodesk@@QEAA@XZ=oz_maya_unexpected")   // public: __cdecl MDagPathArray::~MDagPathArray(void)
#pragma comment(linker, "/alternatename:??0MDagPathArray@OpenMaya20260000@Maya@Autodesk@@QEAA@AEBV0123@@Z=oz_maya_unexpected")   // public: __cdecl MDagPathArray::MDagPathArray(MDagPathArray const &)
#pragma comment(linker, "/alternatename:??0MDagPathArray@OpenMaya20260000@Maya@Autodesk@@QEAA@XZ=oz_maya_unexpected")   // public: __cdecl MDagPathArray::MDagPathArray(void)
#pragma comment(linker, "/alternatename:??1MString@OpenMaya20260000@Maya@Autodesk@@QEAA@XZ=oz_maya_unexpected")   // public: __cdecl MString::~MString(void)
#pragma comment(linker, "/alternatename:??0MString@OpenMaya20260000@Maya@Autodesk@@QEAA@AEBV0123@@Z=oz_maya_unexpected")   // public: __cdecl MString::MString(MString const &)
#pragma comment(linker, "/alternatename:??1MStringArray@OpenMaya20260000@Maya@Autodesk@@QEAA@XZ=oz_maya_unexpected")   // public: __cdecl MStringArray::~MStringArray(void)
#pragma comment(linker, "/alternatename:??0MStringArray@OpenMaya20260000@Maya@Autodesk@@QEAA@AEBV0123@@Z=oz_maya_unexpected")   // public: __cdecl MStringArray::MStringArray(MStringArray const &)
#pragma comment(linker, "/alternatename:??4MDagPath@OpenMaya20260000@Maya@Autodesk@@QEAAAEAV0123@AEBV0123@@Z=oz_maya_unexpected")   // public: MDagPath & __cdecl MDagPath::operator=(MDagPath const &)
#pragma comment(linker, "/alternatename:??4MDagPathArray@OpenMaya20260000@Maya@Autodesk@@QEAAAEAV0123@AEBV0123@@Z=oz_maya_unexpected")   // public: MDagPathArray & __cdecl MDagPathArray::operator=(MDagPathArray const &)
#pragma comment(linker, "/alternatename:?cartesianize@MFloatPoint@OpenMaya20260000@Maya@Autodesk@@QEAAAEAV1234@XZ=oz_maya_unexpected")   // public: MFloatPoint & __cdecl MFloatPoint::cartesianize(void)
#pragma comment(linker, "/alternatename:??4MString@OpenMaya20260000@Maya@Autodesk@@QEAAAEAV0123@AEBV0123@@Z=oz_maya_unexpected")   // public: MString & __cdecl MString::operator=(MString const &)
#pragma comment(linker, "/alternatename:??4MStringArray@OpenMaya20260000@Maya@Autodesk@@QEAAAEAV0123@AEBV0123@@Z=oz_maya_unexpected")   // public: MStringArray & __cdecl MStringArray::operator=(MStringArray const &)
#pragma comment(linker, "/alternatename:??1MDagPath@OpenMaya20260000@Maya@Autodesk@@UEAA@XZ=oz_maya_unexpected")   // public: virtual __cdecl MDagPath::~MDagPath(void)
#pragma comment(linker, "/alternatename:??1MClearOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA@XZ=oz_maya_unexpected")   // public: virtual __cdecl MHWRender::MClearOperation::~MClearOperation(void)
#pragma comment(linker, "/alternatename:??1MDataServerOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA@XZ=oz_maya_unexpected")   // public: virtual __cdecl MHWRender::MDataServerOperation::~MDataServerOperation(void)
#pragma comment(linker, "/alternatename:??1MHUDRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA@XZ=oz_maya_unexpected")   // public: virtual __cdecl MHWRender::MHUDRender::~MHUDRender(void)
#pragma comment(linker, "/alternatename:??1MPresentTarget@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA@XZ=oz_maya_unexpected")   // public: virtual __cdecl MHWRender::MPresentTarget::~MPresentTarget(void)
#pragma comment(linker, "/alternatename:??1MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA@XZ=oz_maya_unexpected")   // public: virtual __cdecl MHWRender::MPxDrawOverride::~MPxDrawOverride(void)
#pragma comment(linker, "/alternatename:??1MQuadRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA@XZ=oz_maya_unexpected")   // public: virtual __cdecl MHWRender::MQuadRender::~MQuadRender(void)
#pragma comment(linker, "/alternatename:??1MRenderOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA@XZ=oz_maya_unexpected")   // public: virtual __cdecl MHWRender::MRenderOperation::~MRenderOperation(void)
#pragma comment(linker, "/alternatename:??1MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA@XZ=oz_maya_unexpected")   // public: virtual __cdecl MHWRender::MSceneRender::~MSceneRender(void)
#pragma comment(linker, "/alternatename:??1MSelectionContext@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA@XZ=oz_maya_unexpected")   // public: virtual __cdecl MHWRender::MSelectionContext::~MSelectionContext(void)
#pragma comment(linker, "/alternatename:??1MUserRenderOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA@XZ=oz_maya_unexpected")   // public: virtual __cdecl MHWRender::MUserRenderOperation::~MUserRenderOperation(void)
#pragma comment(linker, "/alternatename:??1MPxData@OpenMaya20260000@Maya@Autodesk@@UEAA@XZ=oz_maya_unexpected")   // public: virtual __cdecl MPxData::~MPxData(void)
#pragma comment(linker, "/alternatename:?hasUIDrawables@MHUDRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA_NXZ=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MHUDRender::hasUIDrawables(void)const 
#pragma comment(linker, "/alternatename:?enableSRGBWrite@MPresentTarget@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA_NXZ=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MPresentTarget::enableSRGBWrite(void)
#pragma comment(linker, "/alternatename:?disableInternalBoundingBoxDraw@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA_NXZ=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MPxDrawOverride::disableInternalBoundingBoxDraw(void)const 
#pragma comment(linker, "/alternatename:?excludedFromPostEffects@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA_NXZ=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MPxDrawOverride::excludedFromPostEffects(void)const 
#pragma comment(linker, "/alternatename:?hasUIDrawables@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA_NXZ=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MPxDrawOverride::hasUIDrawables(void)const 
#pragma comment(linker, "/alternatename:?isBounded@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA_NAEBVMDagPath@345@0@Z=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MPxDrawOverride::isBounded(MDagPath const &,MDagPath const &)const 
#pragma comment(linker, "/alternatename:?isTransparent@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA_NXZ=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MPxDrawOverride::isTransparent(void)const 
#pragma comment(linker, "/alternatename:?refineSelectionPath@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA_NAEBVMSelectionInfo@2345@AEBVMRenderItem@2345@AEAVMDagPath@345@AEAVMObject@345@AEAVMSelectionMask@345@@Z=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MPxDrawOverride::refineSelectionPath(MHWRender::MSelectionInfo const &,MHWRender::MRenderItem const &,MDagPath &,MObject &,MSelectionMask &)
#pragma comment(linker, "/alternatename:?traceCallSequence@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA_NXZ=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MPxDrawOverride::traceCallSequence(void)const 
#pragma comment(linker, "/alternatename:?userSelect@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA_NAEAVMSelectionInfo@2345@AEBVMDrawContext@2345@AEAVMPoint@345@PEBVMUserData@345@@Z=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MPxDrawOverride::userSelect(MHWRender::MSelectionInfo &,MHWRender::MDrawContext const &,MPoint &,MUserData const *)
#pragma comment(linker, "/alternatename:?userSelect@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA_NAEBVMSelectionInfo@2345@AEBVMDrawContext@2345@AEBVMDagPath@345@PEBVMUserData@345@AEAVMSelectionList@345@AEAVMPointArray@345@@Z=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MPxDrawOverride::userSelect(MHWRender::MSelectionInfo const &,MHWRender::MDrawContext const &,MDagPath const &,MUserData const *,MSelectionList &,MPointArray &)
#pragma comment(linker, "/alternatename:?wantUserSelection@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA_NXZ=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MPxDrawOverride::wantUserSelection(void)const 
#pragma comment(linker, "/alternatename:?enableSRGBWrite@MRenderOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA_NXZ=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MRenderOperation::enableSRGBWrite(void)
#pragma comment(linker, "/alternatename:?getInputTargetDescription@MRenderOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA_NAEBVMString@345@AEAVMRenderTargetDescription@2345@@Z=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MRenderOperation::getInputTargetDescription(MString const &,MHWRender::MRenderTargetDescription &)
#pragma comment(linker, "/alternatename:?hasUIDrawables@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA_NXZ=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MSceneRender::hasUIDrawables(void)const 
#pragma comment(linker, "/alternatename:?hasUIDrawables@MUserRenderOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA_NXZ=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MUserRenderOperation::hasUIDrawables(void)const 
#pragma comment(linker, "/alternatename:?requiresLightData@MUserRenderOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA_NXZ=oz_maya_unexpected")   // public: virtual bool __cdecl MHWRender::MUserRenderOperation::requiresLightData(void)const 
#pragma comment(linker, "/alternatename:?shadowEnableOverride@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAPEB_NXZ=oz_maya_unexpected")   // public: virtual bool const * __cdecl MHWRender::MSceneRender::shadowEnableOverride(void)
#pragma comment(linker, "/alternatename:?supportedDrawAPIs@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA?AW4DrawAPI@2@XZ=oz_maya_unexpected")   // public: virtual enum MHWRender::DrawAPI __cdecl MHWRender::MPxDrawOverride::supportedDrawAPIs(void)const 
#pragma comment(linker, "/alternatename:?cullingOverride@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA?AW4MCullingOption@12345@XZ=oz_maya_unexpected")   // public: virtual enum MHWRender::MSceneRender::MCullingOption __cdecl MHWRender::MSceneRender::cullingOverride(void)
#pragma comment(linker, "/alternatename:?displayModeOverride@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA?AW4MDisplayMode@12345@XZ=oz_maya_unexpected")   // public: virtual enum MHWRender::MSceneRender::MDisplayMode __cdecl MHWRender::MSceneRender::displayModeOverride(void)
#pragma comment(linker, "/alternatename:?lightModeOverride@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA?AW4MLightingMode@12345@XZ=oz_maya_unexpected")   // public: virtual enum MHWRender::MSceneRender::MLightingMode __cdecl MHWRender::MSceneRender::lightModeOverride(void)
#pragma comment(linker, "/alternatename:?objectTypeExclusions@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA?AW4MObjectTypeExclusions@12345@XZ=oz_maya_unexpected")   // public: virtual enum MHWRender::MSceneRender::MObjectTypeExclusions __cdecl MHWRender::MSceneRender::objectTypeExclusions(void)
#pragma comment(linker, "/alternatename:?postEffectsOverride@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA?AW4MPostEffectsOverride@12345@XZ=oz_maya_unexpected")   // public: virtual enum MHWRender::MSceneRender::MPostEffectsOverride __cdecl MHWRender::MSceneRender::postEffectsOverride(void)
#pragma comment(linker, "/alternatename:?renderFilterOverride@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA?AW4MSceneFilterOption@12345@XZ=oz_maya_unexpected")   // public: virtual enum MHWRender::MSceneRender::MSceneFilterOption __cdecl MHWRender::MSceneRender::renderFilterOverride(void)
#pragma comment(linker, "/alternatename:?getGlobalLineWidth@MFrameContext@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBAMXZ=oz_maya_unexpected")   // public: virtual float __cdecl MHWRender::MFrameContext::getGlobalLineWidth(void)const 
#pragma comment(linker, "/alternatename:?writableTargets@MRenderOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAHAEAI@Z=oz_maya_unexpected")   // public: virtual int __cdecl MHWRender::MRenderOperation::writableTargets(unsigned int &)
#pragma comment(linker, "/alternatename:?boundingBox@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA?AVMBoundingBox@345@AEBVMDagPath@345@0@Z=oz_maya_unexpected")   // public: virtual MBoundingBox __cdecl MHWRender::MPxDrawOverride::boundingBox(MDagPath const &,MDagPath const &)const 
#pragma comment(linker, "/alternatename:?getTuple@MFrameContext@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA?AVMDoubleArray@345@W4TupleType@12345@PEAVMStatus@345@@Z=oz_maya_unexpected")   // public: virtual MDoubleArray __cdecl MHWRender::MFrameContext::getTuple(enum MHWRender::MFrameContext::TupleType,MStatus *)const 
#pragma comment(linker, "/alternatename:?viewportRectangleOverride@MRenderOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAPEBVMFloatPoint@345@XZ=oz_maya_unexpected")   // public: virtual MFloatPoint const * __cdecl MHWRender::MRenderOperation::viewportRectangleOverride(void)
#pragma comment(linker, "/alternatename:?blendStateOverride@MQuadRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAPEBVMBlendState@2345@XZ=oz_maya_unexpected")   // public: virtual MHWRender::MBlendState const * __cdecl MHWRender::MQuadRender::blendStateOverride(void)
#pragma comment(linker, "/alternatename:?cameraOverride@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAPEBVMCameraOverride@2345@XZ=oz_maya_unexpected")   // public: virtual MHWRender::MCameraOverride const * __cdecl MHWRender::MSceneRender::cameraOverride(void)
#pragma comment(linker, "/alternatename:?cameraOverride@MUserRenderOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAPEBVMCameraOverride@2345@XZ=oz_maya_unexpected")   // public: virtual MHWRender::MCameraOverride const * __cdecl MHWRender::MUserRenderOperation::cameraOverride(void)
#pragma comment(linker, "/alternatename:?clearOperation@MQuadRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAAEAVMClearOperation@2345@XZ=oz_maya_unexpected")   // public: virtual MHWRender::MClearOperation & __cdecl MHWRender::MQuadRender::clearOperation(void)
#pragma comment(linker, "/alternatename:?clearOperation@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAAEAVMClearOperation@2345@XZ=oz_maya_unexpected")   // public: virtual MHWRender::MClearOperation & __cdecl MHWRender::MSceneRender::clearOperation(void)
#pragma comment(linker, "/alternatename:?depthStencilStateOverride@MQuadRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAPEBVMDepthStencilState@2345@XZ=oz_maya_unexpected")   // public: virtual MHWRender::MDepthStencilState const * __cdecl MHWRender::MQuadRender::depthStencilStateOverride(void)
#pragma comment(linker, "/alternatename:?rasterizerStateOverride@MQuadRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAPEBVMRasterizerState@2345@XZ=oz_maya_unexpected")   // public: virtual MHWRender::MRasterizerState const * __cdecl MHWRender::MQuadRender::rasterizerStateOverride(void)
#pragma comment(linker, "/alternatename:?targetOverrideList@MRenderOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAPEBQEAVMRenderTarget@2345@AEAI@Z=oz_maya_unexpected")   // public: virtual MHWRender::MRenderTarget * const * __cdecl MHWRender::MRenderOperation::targetOverrideList(unsigned int &)
#pragma comment(linker, "/alternatename:?shader@MQuadRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAPEBVMShaderInstance@2345@XZ=oz_maya_unexpected")   // public: virtual MHWRender::MShaderInstance const * __cdecl MHWRender::MQuadRender::shader(void)
#pragma comment(linker, "/alternatename:?shaderOverride@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAPEBVMShaderInstance@2345@XZ=oz_maya_unexpected")   // public: virtual MHWRender::MShaderInstance const * __cdecl MHWRender::MSceneRender::shaderOverride(void)
#pragma comment(linker, "/alternatename:?getMatrix@MFrameContext@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA?AVMMatrix@345@W4MatrixType@12345@PEAVMStatus@345@@Z=oz_maya_unexpected")   // public: virtual MMatrix __cdecl MHWRender::MFrameContext::getMatrix(enum MHWRender::MFrameContext::MatrixType,MStatus *)const 
#pragma comment(linker, "/alternatename:?transform@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA?AVMMatrix@345@AEBVMDagPath@345@0@Z=oz_maya_unexpected")   // public: virtual MMatrix __cdecl MHWRender::MPxDrawOverride::transform(MDagPath const &,MDagPath const &)const 
#pragma comment(linker, "/alternatename:?objectSetOverride@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAPEBVMSelectionList@345@XZ=oz_maya_unexpected")   // public: virtual MSelectionList const * __cdecl MHWRender::MSceneRender::objectSetOverride(void)
#pragma comment(linker, "/alternatename:?getViewportDimensions@MFrameContext@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBA?AVMStatus@345@AEAH000@Z=oz_maya_unexpected")   // public: virtual MStatus __cdecl MHWRender::MFrameContext::getViewportDimensions(int &,int &,int &,int &)const 
#pragma comment(linker, "/alternatename:?readASCII@MPxData@OpenMaya20260000@Maya@Autodesk@@UEAA?AVMStatus@234@AEBVMArgList@234@AEAI@Z=oz_maya_unexpected")   // public: virtual MStatus __cdecl MPxData::readASCII(MArgList const &,unsigned int &)
#pragma comment(linker, "/alternatename:?readBinary@MPxData@OpenMaya20260000@Maya@Autodesk@@UEAA?AVMStatus@234@AEAV?$basic_istream@DU?$char_traits@D@std@@@std@@I@Z=oz_maya_unexpected")   // public: virtual MStatus __cdecl MPxData::readBinary(class std::basic_istream<char,struct std::char_traits<char> > &,unsigned int)
#pragma comment(linker, "/alternatename:?writeASCII@MPxData@OpenMaya20260000@Maya@Autodesk@@UEAA?AVMStatus@234@AEAV?$basic_ostream@DU?$char_traits@D@std@@@std@@@Z=oz_maya_unexpected")   // public: virtual MStatus __cdecl MPxData::writeASCII(class std::basic_ostream<char,struct std::char_traits<char> > &)
#pragma comment(linker, "/alternatename:?writeBinary@MPxData@OpenMaya20260000@Maya@Autodesk@@UEAA?AVMStatus@234@AEAV?$basic_ostream@DU?$char_traits@D@std@@@std@@@Z=oz_maya_unexpected")   // public: virtual MStatus __cdecl MPxData::writeBinary(class std::basic_ostream<char,struct std::char_traits<char> > &)
#pragma comment(linker, "/alternatename:?name@MHUDRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBAAEBVMString@345@XZ=oz_maya_unexpected")   // public: virtual MString const & __cdecl MHWRender::MHUDRender::name(void)const 
#pragma comment(linker, "/alternatename:?name@MRenderOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBAAEBVMString@345@XZ=oz_maya_unexpected")   // public: virtual MString const & __cdecl MHWRender::MRenderOperation::name(void)const 
#pragma comment(linker, "/alternatename:?getObjectTypeExclusions@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAA_KXZ=oz_maya_unexpected")   // public: virtual unsigned __int64 __cdecl MHWRender::MSceneRender::getObjectTypeExclusions(void)
#pragma comment(linker, "/alternatename:?addUIDrawables@MHUDRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAXAEAVMUIDrawManager@2345@AEBVMFrameContext@2345@@Z=oz_maya_unexpected")   // public: virtual void __cdecl MHWRender::MHUDRender::addUIDrawables(MHWRender::MUIDrawManager &,MHWRender::MFrameContext const &)
#pragma comment(linker, "/alternatename:?addUIDrawables@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAXAEBVMDagPath@345@AEAVMUIDrawManager@2345@AEBVMFrameContext@2345@PEBVMUserData@345@@Z=oz_maya_unexpected")   // public: virtual void __cdecl MHWRender::MPxDrawOverride::addUIDrawables(MDagPath const &,MHWRender::MUIDrawManager &,MHWRender::MFrameContext const &,MUserData const *)
#pragma comment(linker, "/alternatename:?handleTraceMessage@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEBAXAEBVMString@345@@Z=oz_maya_unexpected")   // public: virtual void __cdecl MHWRender::MPxDrawOverride::handleTraceMessage(MString const &)const 
#pragma comment(linker, "/alternatename:?updateSelectionGranularity@MPxDrawOverride@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAXAEBVMDagPath@345@AEAVMSelectionContext@2345@@Z=oz_maya_unexpected")   // public: virtual void __cdecl MHWRender::MPxDrawOverride::updateSelectionGranularity(MDagPath const &,MHWRender::MSelectionContext &)
#pragma comment(linker, "/alternatename:?addPostUIDrawables@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAXAEAVMUIDrawManager@2345@AEBVMFrameContext@2345@@Z=oz_maya_unexpected")   // public: virtual void __cdecl MHWRender::MSceneRender::addPostUIDrawables(MHWRender::MUIDrawManager &,MHWRender::MFrameContext const &)
#pragma comment(linker, "/alternatename:?addPreUIDrawables@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAXAEAVMUIDrawManager@2345@AEBVMFrameContext@2345@@Z=oz_maya_unexpected")   // public: virtual void __cdecl MHWRender::MSceneRender::addPreUIDrawables(MHWRender::MUIDrawManager &,MHWRender::MFrameContext const &)
#pragma comment(linker, "/alternatename:?postRender@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAXXZ=oz_maya_unexpected")   // public: virtual void __cdecl MHWRender::MSceneRender::postRender(void)
#pragma comment(linker, "/alternatename:?postSceneRender@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAXAEBVMDrawContext@2345@@Z=oz_maya_unexpected")   // public: virtual void __cdecl MHWRender::MSceneRender::postSceneRender(MHWRender::MDrawContext const &)
#pragma comment(linker, "/alternatename:?preRender@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAXXZ=oz_maya_unexpected")   // public: virtual void __cdecl MHWRender::MSceneRender::preRender(void)
#pragma comment(linker, "/alternatename:?preSceneRender@MSceneRender@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAXAEBVMDrawContext@2345@@Z=oz_maya_unexpected")   // public: virtual void __cdecl MHWRender::MSceneRender::preSceneRender(MHWRender::MDrawContext const &)
#pragma comment(linker, "/alternatename:?addUIDrawables@MUserRenderOperation@MHWRender@OpenMaya20260000@Maya@Autodesk@@UEAAXAEAVMUIDrawManager@2345@AEBVMFrameContext@2345@@Z=oz_maya_unexpected")   // public: virtual void __cdecl MHWRender::MUserRenderOperation::addUIDrawables(MHWRender::MUIDrawManager &,MHWRender::MFrameContext const &)

// x-ray (tSolverDraw.drawInFront): never on in the cases of this oracle, a call is a failure
static int g_xrayCalls = 0;

OPENMAYA_MAJOR_NAMESPACE_OPEN

// MPointArray: arr holds a std::vector<MPoint>
static std::vector<MPoint>& pv(void* a) { return *static_cast<std::vector<MPoint>*>(a); }
MPointArray::MPointArray() : arr(new std::vector<MPoint>()), debugPeekValue(nullptr), own(true) {}
MPointArray::MPointArray(const MPointArray& o) : arr(new std::vector<MPoint>(pv(o.arr))), debugPeekValue(nullptr), own(true) {}
MPointArray::~MPointArray() { delete static_cast<std::vector<MPoint>*>(arr); }
MPointArray& MPointArray::operator=(const MPointArray& o)
{
    if (this != &o) pv(arr) = pv(o.arr);
    return *this;
}
const MPoint& MPointArray::operator[](unsigned int i) const { return pv(arr).at(i); }
MPoint& MPointArray::operator[](unsigned int i) { return pv(arr).at(i); }
MStatus MPointArray::setLength(unsigned int n) { pv(arr).resize(n); return MStatus(); }
unsigned int MPointArray::length() const { return (unsigned)pv(arr).size(); }
MStatus MPointArray::append(const MPoint& p) { pv(arr).push_back(p); return MStatus(); }
MStatus MPointArray::clear() { pv(arr).clear(); return MStatus(); }

// MColorArray: arr holds a std::vector<MColor>
static std::vector<MColor>& cv(void* a) { return *static_cast<std::vector<MColor>*>(a); }
MColorArray::MColorArray() : arr(new std::vector<MColor>()), debugPeekValue(nullptr), own(true) {}
MColorArray::MColorArray(const MColorArray& o) : arr(new std::vector<MColor>(cv(o.arr))), debugPeekValue(nullptr), own(true) {}
MColorArray::~MColorArray() { delete static_cast<std::vector<MColor>*>(arr); }
MColorArray& MColorArray::operator=(const MColorArray& o)
{
    if (this != &o) cv(arr) = cv(o.arr);
    return *this;
}
const MColor& MColorArray::operator[](unsigned int i) const { return cv(arr).at(i); }
MColor& MColorArray::operator[](unsigned int i) { return cv(arr).at(i); }
MStatus MColorArray::setLength(unsigned int n) { cv(arr).resize(n); return MStatus(); }
unsigned int MColorArray::length() const { return (unsigned)cv(arr).size(); }
MStatus MColorArray::append(const MColor& c) { cv(arr).push_back(c); return MStatus(); }
MStatus MColorArray::clear() { cv(arr).clear(); return MStatus(); }

MColor::~MColor() {}

MStatus::MStatus(MStatusCode code) : fStatusCode((unsigned char)code), fInternalStatusCode(0), fStatus(code == kSuccess) {}

// Reached by the inline MPoint +/- only when w != 1 (never in the two draws: every point is built with w = 1)
MPoint& MPoint::cartesianize()
{
    if (w != 0.0 && w != 1.0)
    {
        x /= w; y /= w; z /= w;
        w = 1.0;
    }
    return *this;
}

MUserData::MUserData() : fDeleteAfterUse(false) {}
MUserData::~MUserData() {}

MMatrix::MMatrix()
{
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) matrix[i][j] = i == j ? 1.0 : 0.0;
}
MMatrix::MMatrix(const MMatrix& o) { std::memcpy(matrix, o.matrix, sizeof matrix); }
MMatrix::~MMatrix() {}
MMatrix& MMatrix::operator=(const MMatrix& o)
{
    std::memcpy(matrix, o.matrix, sizeof matrix);
    return *this;
}
// Row vector times matrix (Maya convention), w kept: the same stub serves both sides
MPoint MPoint::operator*(const MMatrix& m) const
{
    MPoint r;
    r.x = x * m.matrix[0][0] + y * m.matrix[1][0] + z * m.matrix[2][0] + w * m.matrix[3][0];
    r.y = x * m.matrix[0][1] + y * m.matrix[1][1] + z * m.matrix[2][1] + w * m.matrix[3][1];
    r.z = x * m.matrix[0][2] + y * m.matrix[1][2] + z * m.matrix[2][2] + w * m.matrix[3][2];
    r.w = x * m.matrix[0][3] + y * m.matrix[1][3] + z * m.matrix[2][3] + w * m.matrix[3][3];
    return r;
}

namespace MHWRender
{
static VpLog& vlog(void* d) { return *static_cast<VpLog*>(d); }
MUIDrawManager::MUIDrawManager(void* d) : fData(d) {}
MUIDrawManager::~MUIDrawManager() {}
void MUIDrawManager::beginDrawable(Selectability s, unsigned int name)
{
    VpEv e;
    e.op = VpEv::Begin;
    e.a = (int)s;
    e.b = name;
    vlog(fData).ev.push_back(e);
}
void MUIDrawManager::beginDrawInXray() { ++g_xrayCalls; }
void MUIDrawManager::endDrawInXray() { ++g_xrayCalls; }
void MUIDrawManager::setDepthPriority(unsigned int) { ++g_xrayCalls; }
void MUIDrawManager::endDrawable()
{
    VpEv e;
    e.op = VpEv::End;
    vlog(fData).ev.push_back(e);
}
void MUIDrawManager::setColor(const MColor& c)
{
    VpEv e;
    e.op = VpEv::Color;
    e.c4[0] = fbits(c.r); e.c4[1] = fbits(c.g); e.c4[2] = fbits(c.b); e.c4[3] = fbits(c.a);
    vlog(fData).ev.push_back(e);
}
void MUIDrawManager::setLineWidth(float v)
{
    VpEv e;
    e.op = VpEv::LineWidth;
    e.b = fbits(v);
    vlog(fData).ev.push_back(e);
}
void MUIDrawManager::setPointSize(float v)
{
    VpEv e;
    e.op = VpEv::PointSize;
    e.b = fbits(v);
    vlog(fData).ev.push_back(e);
}
void MUIDrawManager::mesh(Primitive mode, const MPointArray& position, const MVectorArray* normal, const MColorArray* color,
                          const MUintArray* index, const MPointArray* texcoord)
{
    VpEv e;
    e.op = VpEv::Mesh;
    e.a = (int)mode;
    for (unsigned i = 0; i < position.length(); ++i)
    {
        const MPoint& p = position[i];
        e.pts.push_back(dbits(p.x)); e.pts.push_back(dbits(p.y)); e.pts.push_back(dbits(p.z)); e.pts.push_back(dbits(p.w));
    }
    e.flags = (normal ? 1 : 0) | (color ? 2 : 0) | (index ? 4 : 0) | (texcoord ? 8 : 0);
    if (color)
        for (unsigned i = 0; i < color->length(); ++i)
        {
            const MColor& c = (*color)[i];
            e.cols.push_back(fbits(c.r)); e.cols.push_back(fbits(c.g)); e.cols.push_back(fbits(c.b)); e.cols.push_back(fbits(c.a));
        }
    vlog(fData).ev.push_back(e);
}
} // namespace MHWRender

OPENMAYA_NAMESPACE_CLOSE

// Frozen copy of the TSolverDrawData of commit 4d5f752 (settings kept twice: MColor members + the walk style). The
// reference renderer below reads these fields; toNew() builds the data of the current host from them.
struct OldDrawData : public MUserData
{
    OldDrawData() : MUserData() {}

    DrawOutput draw;

    bool showTets        = true;
    bool showAttachments = true;
    bool showBones       = true;
    bool showCollisions  = true;
    bool showFibers      = true;
    bool showRivets      = true;
    bool showCuts        = true;

    MMatrix solverMatrix;

    float  thickness      = 1.2f;
    MColor labelColor     = MColor(0.4f, 0.85f, 1.f, 1.f);

    bool  attachAlways     = false;
    bool  attachProximity  = false;
    float proximityRadius  = 40.f;
    std::vector<char> attachShown;

    struct RivetDraw
    {
        std::string        node_name;
        std::vector<float> seg;
    };
    std::vector<RivetDraw> rivets;

    std::vector<std::vector<MColor>> fatPointColors;
    struct FatProjectLines
    {
        std::string body;
        std::string innerLeaf, outerLeaf;
        std::vector<MPoint> pts;
        std::vector<MColor> cols;
    };
    std::vector<FatProjectLines> fatProjectLines;

    MColor tetColor         = MColor(0.2f, 0.8f, 1.f, 0.7f);
    MColor cutColor         = MColor(1.f, 0.2f, 0.6f, 1.f);
    MColor boneColor        = MColor(0.8f, 0.8f, 0.8f, 0.25f);
    MColor boneEdgeColor    = MColor(1.f, 1.f, 1.f, 0.5f);
    MColor rivetColor       = MColor(1.f, 0.1f, 0.1f, 1.f);
    MColor attachFixedColor   = MColor(1.f, 0.1f, 0.1f, 1.f);
    MColor attachSlidingColor = MColor(0.1f, 0.4f, 1.f, 1.f);
    MColor attachOffColor     = MColor(0.4f, 0.4f, 0.4f, 1.f);
    MColor collisionBoneColor   = MColor(1.f, 0.55f, 0.f, 1.f);
    MColor collisionTissueColor = MColor(0.6f, 1.f, 0.2f, 1.f);
    MColor fiberInColor     = MColor(0.1f, 0.4f, 1.f, 1.f);
    MColor fiberOutColor    = MColor(1.f, 0.9f, 0.1f, 1.f);
    MColor fatInnerColor    = MColor(1.f, 0.35f, 0.1f, 1.f);
    MColor fatOuterColor    = MColor(1.f, 0.85f, 0.3f, 1.f);
    MColor fatClippedColor  = MColor(0.35f, 0.35f, 0.35f, 1.f);
    MColor fiberOffColor    = MColor(0.4f, 0.4f, 0.4f, 1.f);

    static const int kRampSize = 64;
    std::vector<MColor> fiberRamp;
    std::vector<MColor> fiberRestRamp;
    std::vector<MColor> attachmentRamp;
    std::vector<MColor> collisionRamp;
    int    attachmentColorMode = 0;
    int    collisionColorMode  = 0;
    double maxVisualStretch    = 1.0;

    bool                  showAll = false;
    std::set<std::string> selectedTransforms;
    std::set<std::string> selectedNodes;
};

// The walk style the OLD host built at the end of prepareForDraw (verbatim copy of the removed oz_draw_vp2::styleOf)
static OzRgba oldToRgba(const MColor& c) { return OzRgba{c.r, c.g, c.b, c.a}; }
static std::vector<OzRgba> oldToRgba(const std::vector<MColor>& lut)
{
    std::vector<OzRgba> out;
    out.reserve(lut.size());
    for (const MColor& c : lut) out.push_back(oldToRgba(c));
    return out;
}
static OzDrawStyle oldStyleOf(const OldDrawData& dd)
{
    OzDrawStyle s;
    s.showTets        = dd.showTets;
    s.showAttachments = dd.showAttachments;
    s.showBones       = dd.showBones;
    s.showCollisions  = dd.showCollisions;
    s.showFibers      = dd.showFibers;
    s.showCuts        = dd.showCuts;
    s.thickness       = dd.thickness;

    s.tetColor             = oldToRgba(dd.tetColor);
    s.cutColor             = oldToRgba(dd.cutColor);
    s.boneColor            = oldToRgba(dd.boneColor);
    s.boneEdgeColor        = oldToRgba(dd.boneEdgeColor);
    s.attachFixedColor     = oldToRgba(dd.attachFixedColor);
    s.attachSlidingColor   = oldToRgba(dd.attachSlidingColor);
    s.attachOffColor       = oldToRgba(dd.attachOffColor);
    s.collisionBoneColor   = oldToRgba(dd.collisionBoneColor);
    s.collisionTissueColor = oldToRgba(dd.collisionTissueColor);
    s.fiberInColor         = oldToRgba(dd.fiberInColor);
    s.fiberOutColor        = oldToRgba(dd.fiberOutColor);
    s.fiberOffColor        = oldToRgba(dd.fiberOffColor);

    s.fiberRamp      = oldToRgba(dd.fiberRamp);
    s.fiberRestRamp  = oldToRgba(dd.fiberRestRamp);
    s.attachmentRamp = oldToRgba(dd.attachmentRamp);
    s.collisionRamp  = oldToRgba(dd.collisionRamp);

    s.attachmentColorMode = dd.attachmentColorMode;
    s.collisionColorMode  = dd.collisionColorMode;
    s.maxVisualStretch    = dd.maxVisualStretch;
    return s;
}

// OldDrawData -> the data of the current host (style is the single source of the walk settings)
static TSolverDrawData toNew(const OldDrawData& o)
{
    TSolverDrawData n;
    n.draw = o.draw;
    n.style = oldStyleOf(o);
    n.showRivets = o.showRivets;
    n.solverMatrix = o.solverMatrix;
    n.labelColor = o.labelColor;
    n.rivetColor = o.rivetColor;
    n.fatOuterColor = o.fatOuterColor;
    n.fatClippedColor = o.fatClippedColor;
    n.attachAlways = o.attachAlways;
    n.attachProximity = o.attachProximity;
    n.proximityRadius = o.proximityRadius;
    n.attachShown = o.attachShown;
    for (const auto& rd : o.rivets)
    {
        TSolverDrawData::RivetDraw nr;
        nr.node_name = rd.node_name;
        nr.seg = rd.seg;
        n.rivets.push_back(nr);
    }
    n.fatPointColors = o.fatPointColors;
    for (const auto& fl : o.fatProjectLines)
    {
        TSolverDrawData::FatProjectLines nf;
        nf.body = fl.body;
        nf.innerLeaf = fl.innerLeaf;
        nf.outerLeaf = fl.outerLeaf;
        nf.pts = fl.pts;
        nf.cols = fl.cols;
        n.fatProjectLines.push_back(nf);
    }
    n.showAll = o.showAll;
    n.selectedTransforms = o.selectedTransforms;
    n.selectedNodes = o.selectedNodes;
    return n;
}

// The constructor of MUIDrawManager is private outside OPENMAYA_DLL builds; THdrRedraw is its friend in any case
class THdrRedraw
{
public:
    template <class D>
    static void run(VpLog& log, void (*fn)(MHWRender::MUIDrawManager&, const D&), const D& dd)
    {
        MHWRender::MUIDrawManager dm(&log);
        fn(dm, dd);
    }
};

// =====================================================================================================================
// Reference: TSolverDrawOverride::addUIDrawables at commit 4d5f752 (cpp/maya/src/draw/TSolverDrawOverride.cpp 755-1164),
// copied verbatim; only the signature changed (free function, no objPath / frameContext).
// =====================================================================================================================
namespace old_vp2
{
static void old_addUIDrawables(MHWRender::MUIDrawManager& dm,
                               const MUserData* data)
{
    const OldDrawData* dd = static_cast<const OldDrawData*>(data);
    if (!dd) return;
    const float th = dd->thickness;   // tSolverDraw.drawThickness

    // --- Eye on the ground in the corner X = 1, Z = 1 of the solver (its units: follows the scale): the selectable handle
    //     of the draw (the click selects the tSolverDraw itself, plugin_main). The solver axes are drawn by the solver
    //     shape (SofaSolverShapeOverride): a click on them selects the solver transform ---
    {
        MPointArray eye;
        oz_stroke_text::appendDrawMarker(eye, dd->solverMatrix);
        dm.beginDrawable(MHWRender::MUIDrawManager::kSelectable);
        dm.setColor(dd->labelColor);
        dm.setLineWidth(2.f * th);
        dm.mesh(MHWRender::MUIDrawManager::kLines, eye);
        dm.endDrawable();
    }

    // The FEM draw itself is not selectable, except the attachments (a click selects the tAttachment)
    dm.beginDrawable(MHWRender::MUIDrawManager::kNonSelectable);

    // Color of a ramp LUT at t in [0,1] (linear between the samples)
    auto rampAt = [](const std::vector<MColor>& lut, float t) -> MColor
    {
        if (lut.empty()) return MColor(1.f, 1.f, 1.f, 1.f);
        if (!(t > 0.f)) t = 0.f;
        if (t > 1.f) t = 1.f;
        const float f = t * (float)(lut.size() - 1);
        const size_t i0 = (size_t)f;
        const size_t i1 = i0 + 1 < lut.size() ? i0 + 1 : i0;
        const float w = f - (float)i0;
        return MColor(lut[i0].r + (lut[i1].r - lut[i0].r) * w,
                      lut[i0].g + (lut[i1].g - lut[i0].g) * w,
                      lut[i0].b + (lut[i1].b - lut[i0].b) * w, 1.f);
    };

    // --- tRivetToBone without locator (old scenes): dotted line CV -> anchor on the bone, point on the anchor.
    //     Always visible (showRivets only) ---
    if (dd->showRivets && !dd->rivets.empty())
    {
        MPointArray lines, dots;
        for (const auto& rd : dd->rivets)
        {
            for (size_t i = 0; i + 5 < rd.seg.size(); i += 6)
            {
                const MPoint a(rd.seg[i], rd.seg[i + 1], rd.seg[i + 2]);
                const MPoint b(rd.seg[i + 3], rd.seg[i + 4], rd.seg[i + 5]);
                const MVector d = b - a;
                const double  len = d.length();
                // Dashes: ~0.4 cm period, 3..40 dashes per segment
                int n = (int)(len / 0.4);
                if (n < 3) n = 3;
                if (n > 40) n = 40;
                for (int k = 0; k < n; ++k)
                {
                    lines.append(a + d * ((double)k / n));
                    lines.append(a + d * ((k + 0.5) / n));
                }
                dots.append(b);
            }
        }
        if (lines.length())
        {
            dm.setColor(dd->rivetColor);
            dm.setLineWidth(1.5f * th);
            dm.setPointSize(6.f * th);
            dm.mesh(MHWRender::MUIDrawManager::kLines, lines);
            dm.mesh(MHWRender::MUIDrawManager::kPoints, dots);
            dm.setLineWidth(1.f * th);
        }
    }

    if (!dd->draw.valid) { dm.endDrawable(); return; }

    const bool                   showAll      = dd->showAll;
    const std::set<std::string>& selTransforms = dd->selectedTransforms;
    const std::set<std::string>& selNodes      = dd->selectedNodes;

    // Nothing selected → nothing drawn, except the attachments shown always / near the cursor
    const bool anyAttachShown = std::find(dd->attachShown.begin(), dd->attachShown.end(), 1) != dd->attachShown.end();
    if (!showAll && selTransforms.empty() && selNodes.empty() && !anyAttachShown) { dm.endDrawable(); return; }

    // Filtering helpers - union: visible if its node OR its transform is in the selection
    // A fat body is also selected through its outer (or any of its surfaces), not only its inner (the body transform)
    std::set<std::string> fatBodiesSelected;
    for (const auto& fs : dd->draw.fatSurfaces)
        if (selTransforms.count(fs.dag_path.substr(fs.dag_path.find_last_of('|') + 1)))
            fatBodiesSelected.insert(fs.transform_name);
    auto tetVisible  = [&](const DrawTetMesh&   tm) -> bool {
        if (showAll) return true;
        if (selNodes.count(tm.node_name)) return true;
        return selTransforms.count(tm.transform_name) != 0 || fatBodiesSelected.count(tm.transform_name) != 0;
    };
    auto boneVisible = [&](const DrawBoneMesh&  bd) -> bool {
        if (showAll) return true;
        if (selNodes.count(bd.node_name)) return true;
        return selTransforms.count(bd.transform_name) != 0;
    };

    auto fiberVisible = [&](const std::string& nodeName, const std::string& transformName) -> bool {
        if (showAll) return true;
        if (selNodes.count(nodeName)) return true;
        return selTransforms.count(transformName) != 0;
    };

    // Every category is sent as ONE batched primitive: one dm.line() per edge made the viewport
    // the bottleneck on large rigs (tens of thousands of tet edges).
    auto pt = [](const float* v) { return MPoint(v[0], v[1], v[2]); };

    // --- 1. Tets ---
    // Reference patched with the tet nodes (same correction as oz_draw::walk): a pair of edges whose two ends are the
    // same point is a node, drawn as a point after the lines.
    if (dd->showTets)
    {
        MPointArray pts, nodes;
        for (const auto& tm : dd->draw.tetMeshes)
        {
            if (!tetVisible(tm)) continue;
            const float* e = tm.edges.data();
            size_t i = 0;
            for (; i + 5 < tm.edges.size(); i += 6)
            {
                if (e[i] == e[i + 3] && e[i + 1] == e[i + 4] && e[i + 2] == e[i + 5])
                    nodes.append(pt(e + i));
                else
                {
                    pts.append(pt(e + i));
                    pts.append(pt(e + i + 3));
                }
            }
            for (; i + 2 < tm.edges.size(); i += 3)
                pts.append(pt(e + i));
        }
        if (pts.length() || nodes.length()) dm.setColor(dd->tetColor);
        if (pts.length())
        {
            dm.setLineWidth(1.f * th);
            dm.mesh(MHWRender::MUIDrawManager::kLines, pts);
        }
        if (nodes.length())
        {
            dm.setPointSize(2.f * th);
            dm.mesh(MHWRender::MUIDrawManager::kPoints, nodes);
        }
    }

    // --- 1b. Cut edges (tFat / tTets cut[]): thicker than the tets, shown with the body ---
    if (dd->showCuts && !dd->draw.cutEdges.empty())
    {
        MPointArray pts;
        for (const auto& ce : dd->draw.cutEdges)
        {
            if (!showAll && !selNodes.count(ce.node_name) && !selTransforms.count(ce.transform_name)
                && !fatBodiesSelected.count(ce.transform_name)) continue;
            for (size_t i = 0; i + 2 < ce.segments.size(); i += 3) pts.append(pt(ce.segments.data() + i));
        }
        if (pts.length())
        {
            dm.setColor(dd->cutColor);
            dm.setLineWidth(3.f * th);
            dm.mesh(MHWRender::MUIDrawManager::kLines, pts);
            dm.setLineWidth(1.f * th);
        }
    }

    // --- 2. Bones ---
    if (dd->showBones)
    {
        for (const auto& bd : dd->draw.boneMeshes)
        {
            if (!boneVisible(bd)) continue;
            const int nV = (int)bd.verts.size() / 3;
            if (nV == 0) continue;
            auto vtx = [&](int i) { return MPoint(bd.verts[i*3], bd.verts[i*3+1], bd.verts[i*3+2]); };

            if (!bd.tris.empty())
            {
                MPointArray tri;
                tri.setLength((unsigned)bd.tris.size());
                unsigned k = 0;
                for (size_t t = 0; t + 2 < bd.tris.size(); t += 3)
                {
                    const int a = bd.tris[t], b = bd.tris[t+1], c = bd.tris[t+2];
                    if (a >= nV || b >= nV || c >= nV) continue;
                    tri[k++] = vtx(a); tri[k++] = vtx(b); tri[k++] = vtx(c);
                }
                tri.setLength(k);
                dm.setColor(dd->boneColor);
                dm.mesh(MHWRender::MUIDrawManager::kTriangles, tri);
            }
            if (!bd.edges.empty())
            {
                MPointArray lines;
                lines.setLength((unsigned)bd.edges.size());
                unsigned k = 0;
                for (size_t e = 0; e + 1 < bd.edges.size(); e += 2)
                {
                    const int a = bd.edges[e], b = bd.edges[e+1];
                    if (a >= nV || b >= nV) continue;
                    lines[k++] = vtx(a); lines[k++] = vtx(b);
                }
                lines.setLength(k);
                dm.setColor(dd->boneEdgeColor);
                dm.setLineWidth(1.f * th);
                dm.mesh(MHWRender::MUIDrawManager::kLines, lines);
            }
        }
    }

    // --- 3. Attachments (red fixed, blue sliding, grey released / off), per attached vertex:
    //        point on the base (target surface) -> dotted line (points) -> point on the offset point (maintainOffset)
    //        -> line -> point on the attached vertex. The three points are a little bigger than the dots.
    //        At rest with maintainOffset 1 the offset point is the vertex. Shown per attachShown (prepareForDraw),
    //        selectable: a click picks the tAttachment (TSolverDrawOverride::pickAttachment) ---
    if (dd->showAttachments && anyAttachShown)
    {
        MPointArray lines, dots, marks;
        MColorArray lineCols, dotCols, markCols;
        for (size_t ai = 0; ai < dd->draw.attachLines.size() && ai < dd->attachShown.size(); ++ai)
        {
            if (!dd->attachShown[ai]) continue;
            const DrawAttachLine& al = dd->draw.attachLines[ai];
            const MPoint base = pt(al.src), off = pt(al.off), vtx = pt(al.dst);
            MColor col;
            if (al.mode < 0)
            {
                col = dd->attachOffColor;
                col.a = al.alpha > 0.f ? al.alpha : 0.5f;
            }
            else if (dd->attachmentColorMode == 1)
            {
                // By stretch: |vertex - offset point| / maxVisualStretch through the ramp, alpha = weight
                col = rampAt(dd->attachmentRamp, (float)((vtx - off).length() / dd->maxVisualStretch));
                col.a = al.alpha;
            }
            else
            {
                col = al.mode == 0 ? dd->attachFixedColor : dd->attachSlidingColor;
                col.a = al.alpha;
            }

            // base -> offset point, dotted: points every ~0.1 cm (at most 20 between the ends)
            const MVector d = off - base;
            const double len = d.length();
            if (len > 1e-6)
            {
                const int n = std::max(2, std::min(21, (int)(len / 0.1)));
                for (int k = 1; k < n; ++k)
                {
                    dots.append(base + d * ((double)k / n));
                    dotCols.append(col);
                }
            }
            // offset point -> attached vertex: the spring stretch
            lines.append(off); lines.append(vtx);
            lineCols.append(col); lineCols.append(col);
            // base, offset point and attached vertex: points a little bigger than the dots
            marks.append(base); marks.append(off); marks.append(vtx);
            markCols.append(col); markCols.append(col); markCols.append(col);
        }
        if (lines.length())
        {
            dm.endDrawable();
            dm.beginDrawable(MHWRender::MUIDrawManager::kSelectable);
            dm.setLineWidth(1.f * th);
            dm.mesh(MHWRender::MUIDrawManager::kLines, lines, nullptr, &lineCols);
            if (dots.length())
            {
                dm.setPointSize(2.f * th);
                dm.mesh(MHWRender::MUIDrawManager::kPoints, dots, nullptr, &dotCols);
            }
            dm.setPointSize(3.5f * th);
            dm.mesh(MHWRender::MUIDrawManager::kPoints, marks, nullptr, &markCols);
            dm.endDrawable();
            dm.beginDrawable(MHWRender::MUIDrawManager::kNonSelectable);
        }
    }

    // --- 4. Collisions: active contacts of the step, tissue point -> contact point
    //        (orange tissue-bone, yellow-green tissue-tissue) ---
    if (dd->showCollisions && !dd->draw.contactPoints.empty())
    {
        const auto& tf = dd->draw.contactTransforms;
        MPointArray lines, dots;
        MColorArray lineCols, dotCols;
        for (const auto& cp : dd->draw.contactPoints)
        {
            if (!showAll && (cp.tissue < 0 || cp.tissue >= (int)tf.size() || !selTransforms.count(tf[cp.tissue])))
                continue;
            MColor col;
            if (dd->collisionColorMode == 1)
                col = rampAt(dd->collisionRamp, (float)((pt(cp.p) - pt(cp.q)).length() / dd->maxVisualStretch));
            else
                col = cp.kind == 0 ? dd->collisionBoneColor : dd->collisionTissueColor;
            lines.append(pt(cp.p)); lines.append(pt(cp.q));
            lineCols.append(col);   lineCols.append(col);
            dots.append(pt(cp.p));
            dotCols.append(col);
        }
        if (lines.length())
        {
            dm.setLineWidth(1.5f * th);
            dm.setPointSize(5.f * th);
            dm.mesh(MHWRender::MUIDrawManager::kLines, lines, nullptr, &lineCols);
            dm.mesh(MHWRender::MUIDrawManager::kPoints, dots, nullptr, &dotCols);
            dm.setLineWidth(1.f * th);
        }
    }

    // --- 5. Muscle fibers: one segment per (fiber, tet), pale pink (relaxed) -> red (fully activated),
    //        alpha = painted weight * envelope, grey when the envelope is off (activation < 0).
    //        Painted endPoints: in = blue, out = yellow ---
    if (dd->showFibers && (!dd->draw.fiberSegments.empty() || !dd->draw.fiberPoints.empty()))
    {
        MPointArray lines, dots;
        MColorArray lineCols, dotCols;
        for (const auto& fs : dd->draw.fiberSegments)
        {
            if (!fiberVisible(fs.node_name, fs.transform_name)) continue;
            MColor col;
            if (fs.activation < 0.f)
                col = MColor(dd->fiberOffColor.r, dd->fiberOffColor.g, dd->fiberOffColor.b, fs.alpha);
            else if (fs.rest_excitation > 0.f)
            {
                // Pre-contracted rest: a - n remapped to [0,1] (0.5 = at the tone, below = relaxed, above = more
                // activated) through the rest ramp. Default ramp: blue -> grey -> red.
                const float n = fs.rest_excitation > 1.f ? 1.f : fs.rest_excitation;
                const float a = fs.activation > 1.f ? 1.f : fs.activation;
                const float d = a - n;
                float u;
                if (d >= 0.f)
                {
                    const float t = n < 1.f ? (d / (1.f - n) > 1.f ? 1.f : d / (1.f - n)) : 0.f;
                    u = 0.5f + 0.5f * t;
                }
                else
                {
                    const float t = -d / n > 1.f ? 1.f : -d / n;
                    u = 0.5f - 0.5f * t;
                }
                col = rampAt(dd->fiberRestRamp, u);
                col.a = fs.alpha;
            }
            else
            {
                const float a = fs.activation > 1.f ? 1.f : fs.activation;
                col = rampAt(dd->fiberRamp, a);
                col.a = fs.alpha;
            }
            lines.append(pt(fs.p0)); lines.append(pt(fs.p1));
            lineCols.append(col);    lineCols.append(col);
        }
        for (const auto& fp : dd->draw.fiberPoints)
        {
            if (!fiberVisible(fp.node_name, fp.transform_name)) continue;
            dots.append(pt(fp.p));
            dotCols.append(fp.kind == 0 ? dd->fiberInColor : dd->fiberOutColor);
        }
        if (lines.length())
        {
            dm.setLineWidth(2.f * th);
            dm.mesh(MHWRender::MUIDrawManager::kLines, lines, nullptr, &lineCols);
            dm.setLineWidth(1.f * th);
        }
        if (dots.length())
        {
            dm.setPointSize(6.f * th);
            dm.mesh(MHWRender::MUIDrawManager::kPoints, dots, nullptr, &dotCols);
        }
    }

    // --- 6. Projected fat (tFatProject.drawMode / drawLines): the fat surfaces coloured per vertex (kind, thickness or
    //        target), grey behind a clip plane, and the outer -> inner segments. The fat has no draw of its own: its sim
    //        mesh shows both surfaces ---
    if (!dd->draw.fatSurfaces.empty())
    {
        MPointArray dots;
        MColorArray cols;
        for (size_t k = 0; k < dd->draw.fatSurfaces.size(); ++k)
        {
            const auto& fs = dd->draw.fatSurfaces[k];
            const int nV = (int)fs.verts.size() / 3;
            if (k >= dd->fatPointColors.size() || (int)dd->fatPointColors[k].size() != nV) continue;   // not coloured
            // visible when the fat body or any of its surfaces (inner / outer transform) is selected
            if (!showAll && !selTransforms.count(fs.transform_name) && !fatBodiesSelected.count(fs.transform_name)) continue;
            std::vector<char> clipped((size_t)nV, 0);
            for (int c : fs.clipped) if (c >= 0 && c < nV) clipped[(size_t)c] = 1;
            const std::vector<MColor>& pc = dd->fatPointColors[k];
            for (int i = 0; i < nV; ++i)
            {
                dots.append(MPoint(fs.verts[i * 3], fs.verts[i * 3 + 1], fs.verts[i * 3 + 2]));
                cols.append(clipped[(size_t)i] ? dd->fatClippedColor : pc[(size_t)i]);
            }
        }
        if (dots.length())
        {
            dm.setPointSize(3.f * th);
            dm.mesh(MHWRender::MUIDrawManager::kPoints, dots, nullptr, &cols);
        }
        // projected fat: outer -> inner segment per vertex (tFatProject.drawLines)
        MPointArray segs;
        MColorArray segCols;
        for (const auto& fl : dd->fatProjectLines)
        {
            if (!showAll && !selTransforms.count(fl.body) && !fatBodiesSelected.count(fl.body)) continue;
            for (size_t i = 0; i < fl.pts.size(); ++i)
            {
                segs.append(fl.pts[i]);
                segCols.append(fl.cols[i]);
            }
        }
        if (segs.length())
        {
            dm.setLineWidth(1.f * th);
            dm.mesh(MHWRender::MUIDrawManager::kLines, segs, nullptr, &segCols);
        }
    }

    dm.endDrawable();
}
} // namespace old_vp2

static void runOld(MHWRender::MUIDrawManager& dm, const OldDrawData& dd) { old_vp2::old_addUIDrawables(dm, &dd); }
static void runNew(MHWRender::MUIDrawManager& dm, const TSolverDrawData& dd) { oz_draw_vp2::addUIDrawables(dm, dd); }

// =====================================================================================================================
// Random draws
// =====================================================================================================================
struct Rng
{
    std::mt19937 g;
    explicit Rng(uint32_t s) : g(s) {}
    int i(int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(g); }        // [lo, hi]
    bool b(int pct) { return i(0, 99) < pct; }
    float f(float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(g); }
    template <class T> const T& pick(const std::vector<T>& v) { return v[(size_t)i(0, (int)v.size() - 1)]; }
};

static const std::vector<std::string> kXforms = {"bodyA", "bodyB", "boneC", "fatD", "fatD_outer", "muscleE", ""};
static const std::vector<std::string> kNodes = {"tTets1", "tTets2", "tBone1", "tAttachment1", "tAttachment2", "tFiber1", ""};

static std::map<std::string, int> g_cov;
static void cov(const std::string& k) { ++g_cov[k]; }

static float coord(Rng& r)
{
    switch (r.i(0, 9))
    {
    case 0: return 0.f;
    case 1: return r.f(-1e3f, 1e3f);
    case 2: return r.f(-1e-3f, 1e-3f);
    default: return r.f(-20.f, 20.f);
    }
}
static void p3(Rng& r, float* p) { p[0] = coord(r); p[1] = coord(r); p[2] = coord(r); }
static std::vector<float> floats(Rng& r, int n)
{
    std::vector<float> v((size_t)n);
    for (float& x : v) x = coord(r);
    return v;
}
static MColor rcol(Rng& r) { return MColor(r.f(0.f, 1.f), r.f(0.f, 1.f), r.f(0.f, 1.f), r.b(10) ? 0.f : r.f(0.f, 1.f)); }
static std::vector<MColor> rramp(Rng& r)
{
    static const int sizes[] = {0, 1, 2, 3, 7, 64};
    std::vector<MColor> v((size_t)sizes[r.i(0, 5)]);
    for (MColor& c : v) c = rcol(r);
    return v;
}
// Fiber activation / rest excitation edge values
static float actv(Rng& r)
{
    static const float v[] = {-1.f, -0.5f, 0.f, 0.25f, 0.5f, 1.f, 1.5f, 3.f};
    return r.b(50) ? v[r.i(0, 7)] : r.f(-0.2f, 1.3f);
}
static float restv(Rng& r)
{
    static const float v[] = {0.f, 0.f, 0.3f, 0.5f, 1.f, 1.f, 2.f, -0.5f};
    return r.b(60) ? v[r.i(0, 7)] : r.f(0.f, 1.2f);
}

static void genDraw(Rng& r, DrawOutput& d)
{
    d.frame = r.i(-3, 50);
    d.valid = r.b(88);
    for (int k = r.i(0, 3); k > 0; --k)
    {
        DrawTetMesh tm;
        tm.name = "shape" + std::to_string(k);
        tm.transform_name = r.pick(kXforms);
        tm.node_name = r.pick(kNodes);
        const int n = r.b(80) ? 6 * r.i(0, 8) : r.i(0, 20);   // sometimes not whole edges
        tm.edges = floats(r, n);
        if (r.b(40))   // tet nodes: pairs whose two ends are the same point, sometimes before a lone end
            for (int j = r.i(1, 4); j > 0; --j)
            {
                const std::vector<float> p = floats(r, 3);
                const size_t at = (tm.edges.size() / 6) * 6;
                tm.edges.insert(tm.edges.begin() + (std::ptrdiff_t)at, p.begin(), p.end());
                tm.edges.insert(tm.edges.begin() + (std::ptrdiff_t)at, p.begin(), p.end());
            }
        d.tetMeshes.push_back(tm);
    }
    for (int k = r.i(0, 3); k > 0; --k)
    {
        DrawCutEdges ce;
        ce.transform_name = r.pick(kXforms);
        ce.node_name = r.pick(kNodes);
        ce.segments = floats(r, r.b(80) ? 6 * r.i(0, 5) : r.i(0, 14));
        d.cutEdges.push_back(ce);
    }
    for (int k = r.i(0, 3); k > 0; --k)
    {
        DrawBoneMesh bm;
        bm.name = "boneShape" + std::to_string(k);
        bm.transform_name = r.pick(kXforms);
        bm.node_name = r.pick(kNodes);
        bm.dag_path = "|" + bm.transform_name + "|" + bm.name;
        const int nV = r.b(15) ? 0 : r.i(1, 8);
        bm.verts = floats(r, r.b(90) ? 3 * nV : 3 * nV + r.i(1, 2));
        const int nT = r.b(20) ? 0 : r.i(1, 6);
        for (int t = 0; t < 3 * nT + (r.b(10) ? r.i(1, 2) : 0); ++t)
            bm.tris.push_back(r.b(8) ? nV + r.i(0, 3) : r.i(0, nV > 0 ? nV - 1 : 0));   // out of range (>= nV) sometimes
        const int nE = r.b(20) ? 0 : r.i(1, 8);
        for (int e = 0; e < 2 * nE + (r.b(10) ? 1 : 0); ++e)
            bm.edges.push_back(r.b(8) ? nV + r.i(0, 3) : r.i(0, nV > 0 ? nV - 1 : 0));
        d.boneMeshes.push_back(bm);
    }
    for (int k = r.b(10) ? r.i(10, 40) : r.i(0, 8); k > 0; --k)
    {
        DrawAttachLine al;
        p3(r, al.src);
        p3(r, al.dst);
        switch (r.i(0, 5))
        {
        case 0: std::memcpy(al.off, al.src, sizeof al.off); break;                                   // length 0
        case 1:   // around the 1e-6 threshold
        {
            const float e = r.b(50) ? 1e-7f : 3e-6f;
            if (r.b(70)) for (int c = 0; c < 3; ++c) al.src[c] = r.f(-1e-3f, 1e-3f);   // small coordinates: the offset survives
            for (int c = 0; c < 3; ++c) al.off[c] = al.src[c] + r.f(-e, e);
            break;
        }
        case 2: for (int c = 0; c < 3; ++c) al.off[c] = al.src[c] + r.f(-0.15f, 0.15f); break;     // few dots
        case 3: std::memcpy(al.off, al.dst, sizeof al.off); break;
        default: p3(r, al.off); break;                                                               // long: clamp 21
        }
        al.alpha = r.b(15) ? 0.f : r.f(0.f, 1.f);
        al.mode = r.i(-1, 1);
        al.src_transform = r.pick(kXforms);
        al.dst_transform = r.pick(kXforms);
        al.node_name = r.pick(kNodes);
        d.attachLines.push_back(al);
    }
    for (int k = r.i(0, 3); k > 0; --k) d.contactTransforms.push_back(r.pick(kXforms));
    for (int k = r.i(0, 7); k > 0; --k)
    {
        DrawContactPoint cp;
        p3(r, cp.p);
        if (r.b(15)) std::memcpy(cp.q, cp.p, sizeof cp.q);
        else p3(r, cp.q);
        cp.kind = r.i(0, 1);
        cp.tissue = r.i(-2, (int)d.contactTransforms.size() + 1);   // out of range both ways
        d.contactPoints.push_back(cp);
    }
    for (int k = r.i(0, 7); k > 0; --k)
    {
        DrawFiberSegment fs;
        p3(r, fs.p0);
        p3(r, fs.p1);
        fs.alpha = r.b(10) ? 0.f : r.f(0.f, 1.f);
        fs.activation = actv(r);
        fs.rest_excitation = restv(r);
        if (r.b(10)) fs.activation = fs.rest_excitation;   // at the tone
        fs.node_name = r.pick(kNodes);
        fs.transform_name = r.pick(kXforms);
        d.fiberSegments.push_back(fs);
    }
    for (int k = r.i(0, 4); k > 0; --k)
    {
        DrawFiberPoint fp;
        p3(r, fp.p);
        fp.kind = r.i(0, 2);
        fp.node_name = r.pick(kNodes);
        fp.transform_name = r.pick(kXforms);
        d.fiberPoints.push_back(fp);
    }
    for (int k = r.i(0, 3); k > 0; --k)
    {
        DrawFatSurface fs;
        const std::string leaf = r.pick(kXforms);
        switch (r.i(0, 3))
        {
        case 0: fs.dag_path = leaf; break;                       // no '|'
        case 1: fs.dag_path = "|grp|" + leaf; break;
        case 2: fs.dag_path = "|" + leaf; break;
        default: fs.dag_path = "|grp|" + leaf + "|"; break;      // trailing '|': empty leaf
        }
        fs.transform_name = r.pick(kXforms);
        fs.side = r.i(1, 2);
        const int nV = r.i(0, 6);
        fs.verts = floats(r, 3 * nV);
        for (int c = r.i(0, 3); c > 0; --c) fs.clipped.push_back(r.i(-1, nV + 1));
        d.fatSurfaces.push_back(fs);
    }
}

static void genData(Rng& r, OldDrawData& dd)
{
    genDraw(r, dd.draw);
    dd.showTets = r.b(80);
    dd.showAttachments = r.b(80);
    dd.showBones = r.b(80);
    dd.showCollisions = r.b(80);
    dd.showFibers = r.b(80);
    dd.showRivets = r.b(80);
    dd.showCuts = r.b(80);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) dd.solverMatrix.matrix[i][j] = r.b(50) ? (i == j ? 1.0 : 0.0) : (double)r.f(-3.f, 3.f);
    static const float th[] = {1.2f, 1.f, 0.5f, 2.75f};
    dd.thickness = r.b(70) ? th[r.i(0, 3)] : r.f(0.05f, 4.f);
    dd.labelColor = rcol(r);
    dd.attachAlways = r.b(30);
    dd.attachProximity = r.b(30);
    dd.proximityRadius = r.f(1.f, 80.f);
    // attachShown: right size, shorter or longer than attachLines; 0 / 1
    {
        const int n = (int)dd.draw.attachLines.size();
        int len = n;
        if (r.b(20)) len = r.i(0, n);
        else if (r.b(10)) len = n + r.i(1, 3);
        const int pct = r.i(0, 100);
        dd.attachShown.assign((size_t)len, 0);
        for (char& c : dd.attachShown) c = r.b(pct) ? 1 : 0;
    }
    for (int k = r.b(30) ? r.i(1, 2) : 0; k > 0; --k)
    {
        OldDrawData::RivetDraw rd;
        rd.node_name = "rivet" + std::to_string(k);
        rd.seg = floats(r, r.b(80) ? 6 * r.i(0, 3) : r.i(0, 13));
        if (r.b(30) && rd.seg.size() >= 6)
            for (int c = 0; c < 3; ++c) rd.seg[3 + c] = rd.seg[c] + r.f(-0.5f, 0.5f);   // short: n = 3
        dd.rivets.push_back(rd);
    }
    // fatPointColors: per surface, right size or wrong; the list itself sometimes shorter
    {
        size_t n = dd.draw.fatSurfaces.size();
        if (r.b(15) && n) n = (size_t)r.i(0, (int)n - 1);
        dd.fatPointColors.resize(n);
        for (size_t k = 0; k < n; ++k)
        {
            const int nV = (int)dd.draw.fatSurfaces[k].verts.size() / 3;
            const int len = r.b(80) ? nV : (r.b(50) ? 0 : nV + r.i(1, 2));
            for (int i = 0; i < len; ++i) dd.fatPointColors[k].push_back(rcol(r));
        }
    }
    for (int k = r.i(0, 2); k > 0; --k)
    {
        OldDrawData::FatProjectLines fl;
        fl.body = r.pick(kXforms);
        fl.innerLeaf = r.pick(kXforms);
        fl.outerLeaf = r.pick(kXforms);
        for (int i = 2 * r.i(0, 4); i > 0; --i)
        {
            fl.pts.push_back(MPoint(coord(r), coord(r), coord(r)));
            fl.cols.push_back(rcol(r));
        }
        dd.fatProjectLines.push_back(fl);
    }
    dd.tetColor = rcol(r);
    dd.cutColor = rcol(r);
    dd.boneColor = rcol(r);
    dd.boneEdgeColor = rcol(r);
    dd.rivetColor = rcol(r);
    dd.attachFixedColor = rcol(r);
    dd.attachSlidingColor = rcol(r);
    dd.attachOffColor = rcol(r);
    dd.collisionBoneColor = rcol(r);
    dd.collisionTissueColor = rcol(r);
    dd.fiberInColor = rcol(r);
    dd.fiberOutColor = rcol(r);
    (void)rcol(r);   // was fatInnerColor (removed): keeps the random stream
    dd.fatOuterColor = rcol(r);
    dd.fatClippedColor = rcol(r);
    dd.fiberOffColor = rcol(r);
    dd.fiberRamp = rramp(r);
    dd.fiberRestRamp = rramp(r);
    dd.attachmentRamp = rramp(r);
    dd.collisionRamp = rramp(r);
    dd.attachmentColorMode = r.i(0, 2);
    dd.collisionColorMode = r.i(0, 2);
    switch (r.i(0, 5))
    {
    case 0: dd.maxVisualStretch = 1.0; break;
    case 1: dd.maxVisualStretch = 0.0; break;   // division by zero: inf / NaN through the ramp clamp
    case 2: dd.maxVisualStretch = 1e-4; break;
    default: dd.maxVisualStretch = (double)r.f(0.01f, 50.f); break;
    }
    dd.showAll = r.b(20);
    for (int k = r.i(0, 3); k > 0; --k) dd.selectedTransforms.insert(r.b(85) ? r.pick(kXforms) : "unrelated");
    for (int k = r.i(0, 2); k > 0; --k) dd.selectedNodes.insert(r.b(85) ? r.pick(kNodes) : "tOther");
}

// =====================================================================================================================
// Comparison
// =====================================================================================================================
static int g_ok = 0, g_fail = 0;
static int g_printed = 0;

static std::string caseSummary(const OldDrawData& dd)
{
    std::ostringstream os;
    const DrawOutput& d = dd.draw;
    os << "valid=" << d.valid << " tets=" << d.tetMeshes.size() << " cuts=" << d.cutEdges.size()
       << " bones=" << d.boneMeshes.size() << " attach=" << d.attachLines.size() << " attachShown=" << dd.attachShown.size()
       << " contacts=" << d.contactPoints.size() << " fibers=" << d.fiberSegments.size() << "/" << d.fiberPoints.size()
       << " fat=" << d.fatSurfaces.size() << " rivets=" << dd.rivets.size() << " fatLines=" << dd.fatProjectLines.size()
       << " | show tets/att/bones/coll/fib/riv/cuts=" << dd.showTets << dd.showAttachments << dd.showBones << dd.showCollisions
       << dd.showFibers << dd.showRivets << dd.showCuts << " th=" << dd.thickness << " showAll=" << dd.showAll
       << " selT=" << dd.selectedTransforms.size() << " selN=" << dd.selectedNodes.size()
       << " modes att/coll=" << dd.attachmentColorMode << "/" << dd.collisionColorMode
       << " maxVisualStretch=" << dd.maxVisualStretch << " ramps fib/rest/att/coll=" << dd.fiberRamp.size() << "/"
       << dd.fiberRestRamp.size() << "/" << dd.attachmentRamp.size() << "/" << dd.collisionRamp.size();
    return os.str();
}

static void fail(const std::string& label, const std::string& what)
{
    ++g_fail;
    if (g_printed++ < 3) std::printf("FAIL %s: %s\n", label.c_str(), what.c_str());
}

static bool compareStreams(const std::string& label, const std::vector<VpEv>& a, const std::vector<VpEv>& b,
                           const OldDrawData& dd, const char* nameA, const char* nameB)
{
    const size_t n = std::min(a.size(), b.size());
    size_t i = 0;
    while (i < n && a[i] == b[i]) ++i;
    if (i == n && a.size() == b.size()) return true;
    std::ostringstream os;
    os << "call streams differ at call " << i << " (" << nameA << " " << a.size() << " calls, " << nameB << " " << b.size()
       << " calls)\n    case: " << caseSummary(dd);
    const size_t from = i >= 3 ? i - 3 : 0;
    for (size_t k = from; k < i; ++k) os << "\n    same  [" << k << "] " << describe(a[k], 2);
    os << "\n    " << nameA << " [" << i << "] " << (i < a.size() ? describe(a[i]) : std::string("<end of stream>"));
    os << "\n    " << nameB << " [" << i << "] " << (i < b.size() ? describe(b[i]) : std::string("<end of stream>"));
    if (i < a.size() && i < b.size()) os << "\n" << meshDiff(a[i], b[i]);
    fail(label, os.str());
    return false;
}

// OzDrawRecorder calls of a walk as the VP2 events they must become (categories dropped, setSelectable = end + begin)
static std::vector<VpEv> recorderAsVp(const OzDrawRecorder& rec)
{
    std::vector<VpEv> out;
    for (const OzDrawRecorder::Call& k : rec.calls)
    {
        VpEv e;
        switch (k.op)
        {
        case OzDrawRecorder::Op::BeginCategory:
        case OzDrawRecorder::Op::EndCategory: continue;
        case OzDrawRecorder::Op::SetSelectable:
            e.op = VpEv::End;
            out.push_back(e);
            e = VpEv();
            e.op = VpEv::Begin;
            e.a = k.selectable ? (int)MHWRender::MUIDrawManager::kSelectable : (int)MHWRender::MUIDrawManager::kNonSelectable;
            break;
        case OzDrawRecorder::Op::SetColor:
            e.op = VpEv::Color;
            e.c4[0] = fbits(k.color.r); e.c4[1] = fbits(k.color.g); e.c4[2] = fbits(k.color.b); e.c4[3] = fbits(k.color.a);
            break;
        case OzDrawRecorder::Op::SetLineWidth: e.op = VpEv::LineWidth; e.b = fbits(k.value); break;
        case OzDrawRecorder::Op::SetPointSize: e.op = VpEv::PointSize; e.b = fbits(k.value); break;
        case OzDrawRecorder::Op::Mesh:
            e.op = VpEv::Mesh;
            e.a = k.prim == OzPrim::Lines    ? (int)MHWRender::MUIDrawManager::kLines
                  : k.prim == OzPrim::Points ? (int)MHWRender::MUIDrawManager::kPoints
                                             : (int)MHWRender::MUIDrawManager::kTriangles;
            for (size_t p = 0; p + 2 < k.xyz.size(); p += 3)
            {
                e.pts.push_back(dbits(k.xyz[p])); e.pts.push_back(dbits(k.xyz[p + 1])); e.pts.push_back(dbits(k.xyz[p + 2]));
                e.pts.push_back(dbits(1.0));
            }
            if (k.hasColors)
            {
                e.flags = 2;
                for (const OzRgba& c : k.colors)
                {
                    e.cols.push_back(fbits(c.r)); e.cols.push_back(fbits(c.g)); e.cols.push_back(fbits(c.b));
                    e.cols.push_back(fbits(c.a));
                }
            }
            break;
        }
        out.push_back(e);
    }
    return out;
}

// Events before the walk in the VP2 stream: eye (begin, colour, width, mesh, end), begin non selectable, rivets
static size_t walkOffset(const OldDrawData& dd)
{
    bool rivets = false;
    if (dd.showRivets)
        for (const auto& rd : dd.rivets)
            if (rd.seg.size() >= 6) rivets = true;
    return 6 + (rivets ? 6 : 0);
}

// Edge paths reached by a passing case (a run that never reaches a path proves nothing about it)
static void edgeCoverage(const OldDrawData& dd, const std::vector<VpEv>& vp, size_t walkEnd)
{
    if (walkOffset(dd) > 6) cov("rivets drawn");
    if (walkEnd + 1 < vp.size()) cov("section 6 fat drawn");
    for (const VpEv& e : vp)
        if (e.op == VpEv::Mesh && e.pts.empty()) { cov("empty mesh batch"); break; }
    const DrawOutput& d = dd.draw;
    if (!d.valid || !dd.showAttachments) return;
    for (size_t i = 0; i < d.attachLines.size() && i < dd.attachShown.size(); ++i)
    {
        if (!dd.attachShown[i]) continue;
        const DrawAttachLine& al = d.attachLines[i];
        const double dx = (double)al.off[0] - al.src[0], dy = (double)al.off[1] - al.src[1], dz = (double)al.off[2] - al.src[2];
        const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (len == 0.0) cov("attach dots: length 0");
        else if (len <= 1e-6) cov("attach dots: length in ]0, 1e-6]");
        else if (len < 1e-5) cov("attach dots: length in ]1e-6, 1e-5[");
        else if (len / 0.1 >= 21) cov("attach dots: clamp 21");
        if (al.mode < 0) cov(al.alpha > 0.f ? "attach off" : "attach off alpha 0");
        else if (dd.attachmentColorMode == 1) cov("attach by stretch");
    }
    if (dd.showFibers)
        for (const DrawFiberSegment& fs : d.fiberSegments)
        {
            if (fs.activation < 0.f) cov("fiber off");
            else if (fs.rest_excitation > 0.f)
            {
                const float n = fs.rest_excitation > 1.f ? 1.f : fs.rest_excitation;
                const float a = fs.activation > 1.f ? 1.f : fs.activation;
                cov(a - n >= 0.f ? (n < 1.f ? "fiber rest above tone" : "fiber rest n >= 1") : "fiber rest below tone");
            }
        }
    if (dd.showCollisions && !d.contactPoints.empty() && dd.collisionColorMode == 1) cov("collisions by length");
}

static void runCase(const std::string& label, OldDrawData& dd)
{
    VpLog a, b;
    const TSolverDrawData nd = toNew(dd);
    THdrRedraw::run(a, runOld, dd);
    THdrRedraw::run(b, runNew, nd);
    bool ok = compareStreams(label, a.ev, b.ev, dd, "old", "new");

    // View subset (oz_draw::visibleSubset, what prepareForDraw copies out of the solver draw): same VP2 stream as the
    // full draw
    if (ok)
    {
        TSolverDrawData sub = nd;
        const OzDrawSelection fullSel{nd.showAll, nd.selectedTransforms, nd.selectedNodes, nd.attachShown};
        const bool kept = oz_draw::visibleSubset(nd.draw, nd.style, fullSel, sub.draw, sub.attachShown);
        VpLog c;
        THdrRedraw::run(c, runNew, sub);
        ok = compareStreams(label + " (view subset vs full draw)", b.ev, c.ev, dd, "full", "subset");
        if (ok) cov(kept ? "subset kept" : "subset empty");
    }

    // Recorder coherence: walk + OzDrawRecorder = the walk part of the VP2 stream
    if (ok)
    {
        const OzDrawSelection sel{dd.showAll, dd.selectedTransforms, dd.selectedNodes, dd.attachShown};
        OzDrawRecorder rec;
        const OzDrawWalkResult wr = oz_draw::walk(nd.draw, nd.style, sel, rec);
        const std::vector<VpEv> conv = recorderAsVp(rec);
        const size_t off = walkOffset(dd);
        std::vector<VpEv> part;
        if (off <= b.ev.size())
            part.assign(b.ev.begin() + (long long)off, b.ev.begin() + (long long)std::min(b.ev.size(), off + conv.size()));
        ok = compareStreams(label + " (recorder vs VP2 walk part)", part, conv, dd, "vp2", "recorder");
        if (ok && (b.ev.empty() || b.ev.back().op != VpEv::End))
        {
            fail(label, "VP2 stream does not end with endDrawable");
            ok = false;
        }
        if (ok && !wr.reachedEnd && off + conv.size() + 1 != b.ev.size())
        {
            fail(label, "walk stopped at a gate but the VP2 stream draws after it (section 6 without the walk end)");
            ok = false;
        }
        if (ok)
        {
            OzDrawRecorder rec2;
            oz_draw::walk(nd.draw, nd.style, sel, rec2);
            if (rec2.hash() != rec.hash()) { fail(label, "OzDrawRecorder hash not deterministic"); ok = false; }
        }
        if (ok)
        {
            cov(wr.reachedEnd ? "walk reached end" : "walk stopped at a gate");
            for (const auto& kv : rec.counts())
                cov(std::string(OzDrawRecorder::categoryName((OzDrawCategory)kv.first.first)) + " "
                    + OzDrawRecorder::primName((OzPrim)kv.first.second));
            if (!wr.fatBodiesSelected.empty()) cov("fat bodies selected");
            edgeCoverage(dd, b.ev, off + conv.size());
        }
    }
    if (ok)
    {
        ++g_ok;
        size_t meshes = 0;
        for (const VpEv& e : b.ev) meshes += e.op == VpEv::Mesh ? 1 : 0;
        if (meshes > 1) cov("cases with > 1 mesh");
        for (size_t k = 1; k + 1 < b.ev.size(); ++k)
            if (b.ev[k].op == VpEv::Begin && b.ev[k].a == (int)MHWRender::MUIDrawManager::kSelectable)
            {
                cov("selectable attachments");
                break;
            }
    }
}

// ---- fixed cases ----
static void fixedCases()
{
    Rng r(12345);
    {   // nothing selected, no attachment shown: only the eye and the rivets
        OldDrawData dd;
        genData(r, dd);
        dd.draw.valid = true;
        dd.showAll = false;
        dd.selectedTransforms.clear();
        dd.selectedNodes.clear();
        std::fill(dd.attachShown.begin(), dd.attachShown.end(), (char)0);
        runCase("fixed nothing selected", dd);
    }
    {   // draw not valid
        OldDrawData dd;
        genData(r, dd);
        dd.draw.valid = false;
        dd.showAll = true;
        runCase("fixed invalid draw", dd);
    }
    {   // default data (no draw at all)
        OldDrawData dd;
        runCase("fixed default data", dd);
    }
    for (int s = 0; s < 20; ++s)
    {   // everything shown
        OldDrawData dd;
        genData(r, dd);
        dd.draw.valid = true;
        dd.showAll = true;
        dd.showTets = dd.showAttachments = dd.showBones = dd.showCollisions = dd.showFibers = dd.showRivets = dd.showCuts = true;
        dd.attachShown.assign(dd.draw.attachLines.size(), (char)1);
        dd.fatPointColors.resize(dd.draw.fatSurfaces.size());
        for (size_t k = 0; k < dd.draw.fatSurfaces.size(); ++k)
            dd.fatPointColors[k].assign(dd.draw.fatSurfaces[k].verts.size() / 3, MColor(0.3f, 0.6f, 0.9f, 1.f));
        runCase("fixed everything shown " + std::to_string(s), dd);
    }
    {   // only attachments shown by attachShown (nothing selected)
        OldDrawData dd;
        genData(r, dd);
        dd.draw.valid = true;
        dd.showAll = false;
        dd.selectedTransforms.clear();
        dd.selectedNodes.clear();
        if (dd.draw.attachLines.empty())
        {
            DrawAttachLine al{};
            al.off[0] = 1.f;
            al.alpha = 0.5f;
            dd.draw.attachLines.push_back(al);
        }
        dd.attachShown.assign(dd.draw.attachLines.size(), (char)1);
        dd.showAttachments = true;
        runCase("fixed attachments by proximity only", dd);
    }
}

int main(int argc, char** argv)
{
    int cases = 2000;
    uint32_t baseSeed = 0;   // --seed N shifts the random cases (the coverage gate holds for every base seed)
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--seed") == 0 && i + 1 < argc) baseSeed = (uint32_t)std::strtoul(argv[++i], nullptr, 10);
        else if (std::strcmp(argv[i], "--long") == 0 && i + 1 < argc) cases = std::atoi(argv[++i]);
        else cases = std::atoi(argv[i]);
    }
    const auto t0 = std::chrono::steady_clock::now();
    fixedCases();
    for (int seed = 1; seed <= cases; ++seed)
    {
        Rng r((uint32_t)(seed + baseSeed) * 2654435761u);
        OldDrawData dd;
        genData(r, dd);
        runCase("seed " + std::to_string(seed), dd);
    }
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    // coverage gate: every counter below is reached by the three base seeds (default, --seed 1, --seed 2); a generator that
    // stops reaching one proves nothing about that path. Counters not listed stay informative (OZ_*_COVERAGE=1).
    if (cases >= 2000)
    {
        static const char* kRequired[] = {
            "attach by stretch", "attach dots: clamp 21", "attach dots: length 0", "attach dots: length in ]0, 1e-6]",
            "attach dots: length in ]1e-6, 1e-5[", "attach off", "attach off alpha 0", "attachments lines", "attachments points", "bones lines",
            "bones triangles", "cases with > 1 mesh", "collisions by length", "collisions lines", "collisions points", "cuts lines",
            "empty mesh batch", "fat bodies selected", "fiber off", "fiber rest above tone", "fiber rest below tone", "fiber rest n >= 1",
            "fibers lines", "fibers points", "rivets drawn", "section 6 fat drawn", "selectable attachments", "subset empty", "subset kept", "tets lines", "tets points", "walk reached end",
            "walk stopped at a gate" };
        for (const char* k : kRequired) if (g_cov[k] <= 0) fail("coverage", std::string(k) + " never reached (tune the generator)");
    }
    std::printf("coverage:");
    for (const auto& kv : g_cov) std::printf(" [%s %d]", kv.first.c_str(), kv.second);
    std::printf("\n");
    if (g_xrayCalls) fail("x-ray", "x-ray or depth priority call: the cases of this oracle set neither");
    std::printf("test_oz_draw_renderer: %d ok, %d FAIL (%.2f s)\n", g_ok, g_fail, sec);
    return g_fail ? 1 : 0;
}
