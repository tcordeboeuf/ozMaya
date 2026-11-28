#pragma once

#include "OzSolverFrame.h"

#include <maya/MMatrix.h>

// Maya adaptor of OzSolverFrame: computes W', W'^-1 and the inverse-transpose of the linear part with MMatrix from
// the world matrix of the tSolverTransform, then stores their coefficients in the Maya-free frame. The conversion
// helpers, solverUnitFactor and uniformScaleFromDet come from OzSolverFrame.h. A default SolverFrame is the identity frame.
struct SolverFrame : OzSolverFrame
{
    static SolverFrame from(const MMatrix& mIn)
    {
        SolverFrame f;
        // a singular matrix cannot be inverted: behave as the historical identity path
        const double det3 = mIn.det3x3();
        if (det3 == 0.0 || mIn.det4x4() == 0.0) return f;
        f.scale = uniformScaleFromDet(det3);
        // W' = W with the first three rows divided by s (division, so that 100 / 100 is exactly 1)
        MMatrix m = mIn;
        if (f.scale != 1.0)
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) m[i][j] = mIn[i][j] / f.scale;
        bool isId = true;
        for (int i = 0; i < 4 && isId; ++i)
            for (int j = 0; j < 4; ++j)
                if (m[i][j] != (i == j ? 1.0 : 0.0)) { isId = false; break; }
        if (isId) return f;
        const MMatrix winv = m.inverse();
        // normals: n_solver ~ n_world * transpose(inverse(W_lin)) with row vectors = n_world * (W_lin^-1)^T
        MMatrix lin = m;
        for (int k = 0; k < 3; ++k) { lin[3][k] = 0.0; lin[k][3] = 0.0; }
        lin[3][3] = 1.0;
        const MMatrix linvT = lin.inverse().transpose();
        // plain coefficient copies: the stored doubles are the MMatrix ones
        static_cast<OzSolverFrame&>(f) = fromMatrices(m.matrix, winv.matrix, linvT.matrix, f.scale, false);
        return f;
    }

    // MMatrix views of the stored matrices, for the Maya call sites (MPoint * MMatrix)
    MMatrix wMatrix() const { return MMatrix(W); }
    MMatrix winvMatrix() const { return MMatrix(Winv); }
};
