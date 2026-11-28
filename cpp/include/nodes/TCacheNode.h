#pragma once

#include <maya/MPxLocatorNode.h>
#include "OzLocatorChannels.h"
#include <maya/MPxDrawOverride.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MColor.h>
#include <maya/MMatrix.h>

#include "IOzSim.h"   // OzCacheHandle (IOzCache.h), OzSim.dll loaded at runtime

// tCache: simulation cache of a solver (docs/theory/oz_files.rst).
// Locator under its own transform (child of the tSolverTransform). It OWNS the cached frames (oz_cache::CacheStore): deleting the
// node deletes the cache. The cache lives in OzSim.dll behind an OzCacheHandle (IOzCache.h). sofaSolverShape reaches
// it through tCache.oCache -> sofaSolverShape.iCache, plays back the cached frames without solving and records every
// frame it simulates. femCache clears / saves / loads it.
// The cache is RAM only (not stored in the scene); cacheFile is reloaded on scene open when set.
class TCacheNode : public MPxLocatorNode
{
public:
    TCacheNode() = default;
    ~TCacheNode() override;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    void draw(M3dView&, const MDagPath&, M3dView::DisplayStyle, M3dView::DisplayStatus) override {}
    bool isBounded() const override { return false; }
    // localPosition / localScale kept out of the channel box (rule of the Oz custom shapes)
    void postConstructor() override { oz_locator_channels::hideLocalTransform(thisMObject()); }

    static void*   creator();
    static MStatus initialize();

    static MTypeId typeId;
    static MString typeName;
    static MString drawDbClassification;

    static MObject aCache;        // enables / disables the cache (cache transform .cache)
    static MObject aCacheFile;    // file loaded on scene open (set by femCache -save / -load)
    static MObject aStoreSolverState; // record the solver state of every frame (resume from any cached frame); off =
                                      // playback-only cache, about 5x smaller
    static MObject aStoreDraw;    // record the step-dependent draw of every frame (attachments, contacts, fibers)
    static MObject aRevision;     // hidden, bumped by femCache: the solver re-evaluates after a clear / load
    static MObject aColor;
    // -> sofaSolverShape.iCache: 0 disabled, else ((revision + 1) << 2) | (storeDraw << 1) | storeSolverState (a new
    // value per revision, so the solver re-evaluates after femCache)
    static MObject aOutCache;

    // The cache of the node, created on first use; NULL while OzSim.dll is not loaded (the tCache is then inert)
    OzCacheHandle cacheHandle();
    // cacheFile is loaded once, on the first evaluation; a cache loaded / saved by femCache is never reloaded over
    void markFileHandled() { m_fileHandled = true; }
    // false until the first evaluation (or femCache -load / -save): cacheFile has not been looked at yet
    bool fileHandled() const { return m_fileHandled; }
    // The handle if it already exists (never creates one)
    OzCacheHandle existingCacheHandle() const { return m_cache; }

    // Bumps aRevision so that the solver outputs re-evaluate (after femCache changed the frames)
    static void touch(const MObject& cacheNode);

private:
    OzCacheHandle m_cache       = nullptr;
    bool          m_fileHandled = false;
};

struct TCacheDrawData : public MUserData
{
    TCacheDrawData() : MUserData() {}

    MColor  color = MColor(0.3f, 0.8f, 1.f, 1.f);
    MMatrix handle;
};

class TCacheOverride : public MHWRender::MPxDrawOverride
{
public:
    static MHWRender::MPxDrawOverride* creator(const MObject& obj);
    ~TCacheOverride() override = default;

    MHWRender::DrawAPI supportedDrawAPIs() const override;
    MMatrix transform(const MDagPath&, const MDagPath&) const override { return MMatrix::identity; }
    bool    isBounded(const MDagPath&, const MDagPath&) const override { return false; }

    MUserData* prepareForDraw(const MDagPath& objPath, const MDagPath& cameraPath,
                              const MHWRender::MFrameContext& frameContext, MUserData* oldData) override;
    void addUIDrawables(const MDagPath& objPath, MHWRender::MUIDrawManager& drawManager,
                        const MHWRender::MFrameContext& frameContext, const MUserData* data) override;
    bool hasUIDrawables() const override { return true; }

private:
    explicit TCacheOverride(const MObject& obj);
};
