#pragma once

#include <maya/MPxData.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

// MPxData carrying the per-frame result of a tLineOfAction to its tFiber (tLineOfAction.oLineOfActionData
// -> tFiber.iLineOfActionData). Pure transport, the excitation law lives in the solver DLL.
class LineOfActionData : public MPxData
{
public:
    LineOfActionData() = default;
    ~LineOfActionData() override = default;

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

    bool  valid              = false;   // false until the line of action has a start frame length
    float raw                = 0.f;     // r, before the DLL gain
    float max_excitation     = 1.f;     // tLineOfAction.maxExcitation
    float length_m           = 0.f;     // current length L (m)
    float rest_length_m      = 0.f;     // L0 at the start frame (m)
    int   mode               = 0;       // 0 = Standard (raw), 1 = Ratio (pos_excitation + dyn_raw)
    float pos_excitation     = 0.f;     // remap: e_pos, not clamped
    float dyn_raw            = 0.f;     // remap: 2 * (velSens 0.01 v + accSens 1e-4 acc)
    float output_min         = 0.f;     // setRange of the [0, 1] excitation: value at 0 (tLineOfAction.outputMin)
    float output_max         = 1.f;     // value at 1 (tLineOfAction.outputMax)
    // Hermite of the drive inside the frame (tLineOfAction.smoothSubsteps, OzSim 0.47): substep 1 = hermite holds the drive at the
    // previous frame (raw, pos_excitation, dyn_raw), the tangents at the previous frame and at the current frame (per frame)
    int   substep            = 0;
    float hermite[9]         = {0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
};
