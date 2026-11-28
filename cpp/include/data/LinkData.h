#pragma once

#include <maya/MPxData.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

#include <maya/MObject.h>

#include <string>

// Identity of a node in the link registry of the solver DLL: its UUID, followed by "@<absolute name>" when the node comes
// from a referenced file. Two references of one file hold nodes with THE SAME UUID (checked in Maya 2026), but never the
// same namespace-qualified name. Computed from the node alone (no graph walk): safe in a compute.
namespace oz_link
{
    std::string nodeIdentity(const MObject& node);
}

// What a solver link publishes: tSolverLink.oLink -> sofaSolverShape.iLinks[k] of both linked solvers
// (docs/theory/solver_links.rst). Settings only: the surfaces are exchanged inside the solver
// DLL, never through the DG. A shape finds its own side by comparing its UUID with uuidA / uuidB.
struct LinkPayload
{
    std::string name;                 // the tSolverLink node (messages only; identity is `uuid`)
    std::string uuid;                 // oz_link::nodeIdentity of the tSolverLink: key of the DLL registry (UUID, + "@name" when referenced)
    std::string uuidA, uuidB;         // oz_link::nodeIdentity of the sofaSolverShape connected to solverA / solverB ("" when not
                                      // connected). A shape finds its side by comparing oz_link::nodeIdentity(its own node).
    bool        enable           = true;
    double      contactWeight    = 1.0;     // 0..1
    double      activationFrame  = -1e9;    // frame from which the link is active (-1e9: as soon as both solvers simulate)
    int         rampFrames       = 0;       // stiffness ramp after the activation (0: none)
    int         contactRunup     = 0;       // stiffness ramp from the first frame the link acts (0: none)
    double      startFrameA      = -1e9;    // startFrame of the solver transforms (connected by fem -link), -1e9 = unknown
    double      startFrameB      = -1e9;
    double      yieldA           = 1.0;     // 0..1: how much solver A gives way to B (0: A is not pushed by B, B sees A as a bone)
    double      yieldB           = 1.0;
    double      stiffnessScale   = 1.0;
    double      maxContactLength = 0.0;     // [m] 0: the solver's own
    double      armDepth         = 0.01;    // [m] at the activation, deeper points are disarmed, shallower ones get a contact
    bool        extrapolate      = false;   // extrapolate the other surface by its velocity (off: measured unstable, injects energy)
    int         colliderMode     = 1;       // 0 = perBody, 1 = perLink (default): how the other solver is presented as colliders (structural)
    double      relaxation       = 0.5;     // 0..1: the other surface is seen relaxed toward N-2 (damps the frame-to-frame alternation)
    std::string setsA, setsB;         // tSet rule ("@name @name2") filtering the bodies of each side, "" = all
};

// Same pattern as DriverData / SetData: pure transport, serialization is a no-op (transient data, never stored).
class LinkData : public MPxData
{
public:
    LinkData() = default;
    ~LinkData() override = default;

    MStatus         readASCII(const MArgList& args, unsigned int& lastParsedIndex) override;
    MStatus         readBinary(std::istream& in, unsigned int length) override;
    MStatus         writeASCII(std::ostream& out) override;
    MStatus         writeBinary(std::ostream& out) override;
    void            copy(const MPxData& other) override;
    MTypeId         typeId() const override;
    MString         name() const override;

    static void*    creator();

    static MTypeId  kTypeId;
    static MString  kTypeName;

    LinkPayload record;
};
