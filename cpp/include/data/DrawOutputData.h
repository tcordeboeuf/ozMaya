#pragma once

#include <maya/MPxData.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
#include <string>

#include "OzSimDraw.h"

class DrawOutputData : public MPxData
{
public:
    DrawOutputData()  = default;
    ~DrawOutputData() override = default;

    MStatus readASCII(const MArgList&, unsigned int&) override { return MS::kSuccess; }
    MStatus readBinary(std::istream&, unsigned int)   override { return MS::kSuccess; }
    MStatus writeASCII(std::ostream&)                 override { return MS::kSuccess; }
    MStatus writeBinary(std::ostream&)                override { return MS::kSuccess; }

    void    copy(const MPxData& other) override
    {
        const DrawOutputData* src = dynamic_cast<const DrawOutputData*>(&other);
        if (src)
        {
            m_draw = src->m_draw;   // shared, not copied: Maya copies the data on plug reads (one per viewport refresh)
            serial = src->serial;
        }
    }

    MTypeId typeId() const override { return kTypeId; }
    MString name()   const override { return kTypeName; }

    static void* creator() { return new DrawOutputData(); }

    static MTypeId kTypeId;
    static MString kTypeName;

    // Content, shared between the copies of this data (read only once published on oDraw)
    const DrawOutput& get() const
    {
        static const DrawOutput kEmpty;
        return m_draw ? *m_draw : kEmpty;
    }
    // Writable content for the producer (sofaSolverShape compute, on its new data object): unshared first
    DrawOutput& edit()
    {
        if (!m_draw) m_draw = std::make_shared<DrawOutput>();
        else if (m_draw.use_count() > 1) m_draw = std::make_shared<DrawOutput>(*m_draw);
        return *m_draw;
    }

    // Identity of the draw content: a new data object gets a new number, a copy keeps it. The tSolverDraw keeps its view
    // subset of the draw while the number does not change (camera moves, redraws without a new evaluation).
    uint64_t serial = nextSerial();

private:
    std::shared_ptr<DrawOutput> m_draw;

    static uint64_t nextSerial()
    {
        static std::atomic<uint64_t> counter{0};
        return ++counter;
    }
};
