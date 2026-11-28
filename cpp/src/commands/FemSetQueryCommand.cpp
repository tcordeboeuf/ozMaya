#include "FemSetQueryCommand.h"
#include "FemBuilder.h"
#include "FemGlobals.h"
#include "OzSetApply.h"
#include "OzDriverRules.h"
#include "OzOverrideAttrs.h"

#include <maya/MArgDatabase.h>
#include <maya/MArgList.h>
#include <maya/MDagPath.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MGlobal.h>
#include <maya/MSelectionList.h>
#include <maya/MString.h>

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

#define kFlagJson      "-j"
#define kFlagJsonLong  "-json"
#define kFlagPair      "-p"
#define kFlagPairLong  "-pair"
#define kFlagOverrideAttrs     "-oa"
#define kFlagOverrideAttrsLong "-overrideAttrs"
#define kFlagHelp      "-h"
#define kFlagHelpLong  "-help"

namespace {

const char* const kHelp =
    "femSetQuery -json [-pair a b] [solver]\n"
    "  Collision sets of a solver, compiled as the solver does. Returns one JSON string:\n"
    "    solver, shape, active (a master rules the solver), ok, sets[], bodies[], pair (n x n, 1 = collide),\n"
    "    maxIntsPerBody, allAllowed, encodingFallback, diagnostics[], messages[]\n"
    "  sets[]   : index, name, master, enable, priority, connected, depth, rank, rule, tokens[] (begin, end, plus, kind,\n"
    "             atom), bodies[], children[]\n"
    "  bodies[] : index, dllName, kind, transforms[], bodyNodes[] (tTissue / tFat / tCloth / tBone held by the sets),\n"
    "             sets[] (direct membership), collisionSets (encoded integers),\n"
    "             effective (values handed to the solver)\n"
    "  sets[] also carry overrideRule / dampingRule (text), overrideTokens[] / dampingTokens[] (begin, end, valid, atom, driver\n"
    "             = the resolved node or \"\"). Root: drivers[] (name, kind, weight, entries[] attr / value), overrideDiagnostics[].\n"
    "  bodies[] also carry probes[]: the tDampingProbe cited by the dampingRule of the sets of the body (node, set, weight, idMax,\n"
    "             adMax); drivers[] of kind probe carry inertialDampingMax / attachmentDampingMax; probesEnabled = runup switch.\n"
    "  bodies[] also carry overrides[]: the resolved entries of the tAttributeOverride nodes cited by the set of the body\n"
    "             (node, set, attr, value, weight; weight 0 included), in application order.\n"
    "  femSetQuery -overrideAttrs: the table of the overridable attributes (nodeType, attr, default, min, max, hard), no solver needed.\n"
    "  -pair a b: adds pairExplain (collide, keys, deciding body, set and token of the winning verdict)\n"
    "  a / b are DLL names, transforms (short or full path), any transform of a body (a fat: inner or outer) or body nodes.";

const char* const kTokenKinds[] = {"name", "all", "self", "parent", "tissues", "bones", "cloths", "invalid"};

const char* severityName(oz_sets::Severity s)
{
    return s == oz_sets::Severity::kError ? "error" : s == oz_sets::Severity::kWarning ? "warning" : "info";
}

std::string shortName(const std::string& n)
{
    const size_t bar = n.rfind('|');
    return bar == std::string::npos ? n : n.substr(bar + 1);
}

// Body index named by `name`: DLL name, transform name (short or full), or any transform of the body. -1 when unknown.
int findBody(const oz_set_apply::SolverSets& s, const std::string& name)
{
    const std::string leaf = shortName(name);
    for (size_t b = 0; b < s.bodyIn.size(); ++b)
    {
        const oz_sets::BodyIn& bi = s.bodyIn[b];
        if (bi.dllName == name) return (int)b;
        for (const std::string& n : bi.nodeNames)
            if (n == name || n == leaf) return (int)b;
    }
    return -1;
}

} // namespace

nlohmann::json setQueryToJson(const oz_set_apply::SolverSnapshot& snap, const std::string& xf, const std::string& shape,
                      const std::string& pairA, const std::string& pairB, std::string& error)
{
    using nlohmann::json;
    const oz_set_apply::SolverSets& S = snap.sets;
    json root;
    root["solver"] = xf;
    root["shape"]  = shape;
    root["active"] = S.active;
    root["ok"]     = S.result.ok;

    // Bodies as the compiler saw them; without sets (legacy path) the payloads themselves
    json bodies = json::array();
    if (!S.bodyIn.empty())
    {
        for (size_t b = 0; b < S.bodyIn.size(); ++b)
        {
            const oz_sets::BodyIn& bi = S.bodyIn[b];
            json j;
            j["index"]      = (int)b;
            j["dllName"]    = bi.dllName;
            j["kind"]       = bi.kind == oz_sets::kBone ? "bone" : bi.kind == oz_sets::kCloth ? "cloth" : "tissue";
            // the names a rule may cite: the transforms, and the body nodes the sets hold
            json transforms = json::array(), bodyNodes = json::array();
            for (const std::string& n : bi.nodeNames)
            {
                MSelectionList sel;
                MDagPath dp;
                const bool dag = sel.add(MString(n.c_str())) == MS::kSuccess && sel.getDagPath(0, dp) == MS::kSuccess;
                (dag ? transforms : bodyNodes).push_back(n);
            }
            j["transforms"] = transforms;
            j["bodyNodes"]  = bodyNodes;
            json inSets = json::array();
            for (size_t s = 0; s < S.setIn.size(); ++s)
                for (int mb : S.setIn[s].bodies)
                    if (mb == (int)b) { inSets.push_back((int)s); break; }
            j["sets"] = inSets;
            // tAttributeOverride entries that reach the body (direct membership only), in application order
            {
                json ovs = json::array(), pbs = json::array();
                const auto it = snap.overlay.resolved.find(bi.dllName);
                if (it != snap.overlay.resolved.end())
                    for (const oz_driver::Overlay::Resolved& r : it->second)
                    {
                        const oz_driver::Driver& d = snap.overlay.drivers[(size_t)r.driver];
                        if (d.kind == oz_driver::kProbe)
                        {
                            pbs.push_back({ {"node", d.name}, {"set", S.setIn[(size_t)r.set].name}, {"weight", d.weight},
                                            {"idMax", d.inertialDampingMax}, {"adMax", d.attachmentDampingMax} });
                            continue;
                        }
                        for (const oz_driver::Entry& e : d.entries)
                            ovs.push_back({ {"node", d.name}, {"set", S.setIn[(size_t)r.set].name},
                                            {"attr", std::string(oz_override::attrInfo(e.attr).nodeType) + "." + oz_override::attrInfo(e.attr).longName},
                                            {"value", e.value}, {"weight", d.weight} });
                    }
                j["overrides"] = ovs;
                j["probes"]    = pbs;   // tDampingProbe cited by the dampingRule of the sets of the body
            }
            if (S.active)
            {
                j["collisionSets"] = S.result.collisionSets[b];
                const oz_set_apply::EffectiveCollision& e = S.eff[b];
                j["effective"] = { {"collisions", e.collisions}, {"collisionVolume", e.volume}, {"selfCollisions", e.self},
                                   {"contactStiffness", e.stiffness}, {"contactStiffnessExp", e.stiffnessExp},
                                   {"contactSliding", e.sliding} };
            }
            bodies.push_back(j);
        }
    }
    else
    {
        for (size_t b = 0; b < snap.bodies.size(); ++b)
        {
            const GeoPayload& g = *snap.bodies[b];
            json j;
            j["index"]         = (int)b;
            j["dllName"]       = g.name;
            j["kind"]          = g.kind == GeoKind::Collider ? "bone" : g.kind == GeoKind::Cloth ? "cloth" : "tissue";
            j["transforms"]    = json::array({oz_set_apply::bodyTransformPath(g)});
            j["sets"]          = json::array();
            j["collisionSets"] = g.collision_sets;
            bodies.push_back(j);
        }
    }
    root["bodies"] = bodies;

    // Sets
    json sets = json::array();
    for (size_t s = 0; s < S.setIn.size(); ++s)
    {
        const oz_sets::SetIn& si = S.setIn[s];
        json j;
        j["index"]     = (int)s;
        j["name"]      = si.name;
        j["master"]    = si.master;
        j["enable"]    = si.enable;
        j["priority"]  = si.priority;
        j["connected"] = (int)s < S.nConnectedSets;
        j["depth"]     = s < S.result.setDepth.size() ? S.result.setDepth[s] : -1;
        j["rank"]      = s < S.result.setRank.size() ? S.result.setRank[s] : -1;
        j["rule"]      = si.rule;
        json tokens = json::array();
        for (const oz_sets::RuleToken& t : oz_sets::parseRule(si.rule, nullptr, (int)s))
            tokens.push_back({ {"begin", t.begin}, {"end", t.end}, {"plus", t.plus}, {"kind", kTokenKinds[(int)t.kind]}, {"atom", t.atom} });
        j["tokens"]   = tokens;
        // overrideRule / dampingRule: own parser, "@name" tokens (the drivers are resolved by the overlay)
        {
            const SetRecord* rec = s < S.setRecs.size() ? S.setRecs[s] : nullptr;
            j["overrideRule"] = rec ? rec->overrideRule : std::string();
            j["dampingRule"]  = rec ? rec->dampingRule : std::string();
            auto toks = [&](const std::string& rule, bool resolve) {
                json arr = json::array();
                for (const oz_driver::RuleToken& t : oz_driver::parseRule(rule, nullptr, (int)s))
                {
                    std::string driver;
                    if (resolve && t.valid)
                    {
                        const std::string full = oz_driver::resolveName(si.name, t.atom);
                        for (const oz_driver::Driver& d : snap.drivers) if (d.name == full) { driver = d.name; break; }
                    }
                    arr.push_back({ {"begin", t.begin}, {"end", t.end}, {"valid", t.valid}, {"atom", t.atom}, {"driver", driver} });
                }
                return arr;
            };
            j["overrideTokens"] = toks(rec ? rec->overrideRule : std::string(), true);
            j["dampingTokens"]  = toks(rec ? rec->dampingRule : std::string(), true);
        }
        j["bodies"]   = si.bodies;
        j["children"] = si.children;
        sets.push_back(j);
    }
    root["sets"] = sets;

    // Pair matrix, encoding, diagnostics
    if (S.active)
    {
        const int n = S.result.nBodies;
        json pair = json::array();
        for (int a = 0; a < n; ++a)
        {
            json row = json::array();
            for (int b = 0; b < n; ++b) row.push_back((int)S.result.pair[(size_t)a * n + b]);
            pair.push_back(row);
        }
        root["pair"]             = pair;
        root["maxIntsPerBody"]   = S.result.maxIntsPerBody;
        root["allAllowed"]       = S.result.allAllowed;
        root["encodingFallback"] = S.result.encodingFallback;
    }
    json diags = json::array();
    for (const oz_sets::Diagnostic& d : S.result.diagnostics)
        diags.push_back({ {"code", d.code}, {"severity", severityName(d.severity)}, {"message", d.message},
                          {"set", d.set}, {"token", d.token}, {"body", d.body}, {"other", d.other} });
    root["diagnostics"] = diags;
    {
        json drivers = json::array(), ovDiags = json::array();
        for (const oz_driver::Driver& d : snap.drivers)
        {
            json entries = json::array();
            for (const oz_driver::Entry& e : d.entries)
                entries.push_back({ {"attr", std::string(oz_override::attrInfo(e.attr).nodeType) + "." + oz_override::attrInfo(e.attr).longName},
                                    {"value", e.value} });
            drivers.push_back({ {"name", d.name}, {"kind", d.kind == oz_driver::kProbe ? "probe" : "override"},
                                {"weight", d.weight}, {"entries", entries},
                                {"inertialDampingMax", d.inertialDampingMax}, {"attachmentDampingMax", d.attachmentDampingMax} });
        }
        for (const oz_driver::Diag& d : snap.overlay.diagnostics)
            ovDiags.push_back({ {"code", d.code}, {"severity", d.severity >= 1 ? "warning" : "info"}, {"message", d.message},
                                {"set", d.set}, {"token", d.token} });
        root["drivers"] = drivers;
        root["probesEnabled"] = snap.probesEnabled;
        root["overrideDiagnostics"] = ovDiags;
    }
    json msgs = json::array();
    for (const oz_set_apply::Message& m : S.messages)
        msgs.push_back({ {"severity", m.severity >= 2 ? "error" : m.severity == 1 ? "warning" : "info"}, {"text", m.text} });
    root["messages"] = msgs;

    if (!pairA.empty())
    {
        const int a = findBody(S, pairA), b = findBody(S, pairB);
        if (!S.active)       error = "-pair needs a master set connected to the solver";
        else if (a < 0)      error = "-pair: unknown body " + pairA;
        else if (b < 0)      error = "-pair: unknown body " + pairB;
        else if (a == b)     error = "-pair: give two different bodies";
        else
        {
            const oz_sets::PairWhy w = oz_sets::explainPair(S.result, a, b);
            json j;
            j["a"] = a;
            j["b"] = b;
            j["collide"]      = w.collide;
            j["keyAB"]        = w.keyAB;
            j["keyBA"]        = w.keyBA;
            j["decidingBody"] = w.decidingBody;
            j["sourceSet"]    = w.sourceSet;
            j["sourceToken"]  = w.sourceToken;
            if (w.sourceSet >= 0 && (size_t)w.sourceSet < S.setNames.size()) j["sourceSetName"] = S.setNames[(size_t)w.sourceSet];
            root["pairExplain"] = j;
        }
    }
    return root;
}

const char* FemSetQueryCommand::kCommandName = "femSetQuery";

void* FemSetQueryCommand::creator() { return new FemSetQueryCommand(); }

MSyntax FemSetQueryCommand::newSyntax()
{
    MSyntax syntax;
    syntax.addFlag(kFlagJson, kFlagJsonLong);
    syntax.addFlag(kFlagPair, kFlagPairLong, MSyntax::kString, MSyntax::kString);
    syntax.addFlag(kFlagOverrideAttrs, kFlagOverrideAttrsLong);
    syntax.addFlag(kFlagHelp, kFlagHelpLong);
    syntax.setObjectType(MSyntax::kSelectionList, 0);
    syntax.useSelectionAsDefault(true);
    return syntax;
}

MStatus FemSetQueryCommand::doIt(const MArgList& args)
{
    MStatus status;
    MArgDatabase adb(syntax(), args, &status);
    if (!status) return status;
    if (adb.isFlagSet(kFlagHelp))
    {
        setResult(MString(kHelp));
        return MS::kSuccess;
    }
    if (adb.isFlagSet(kFlagOverrideAttrs))
    {
        // The table of tAttributeOverride (OzOverrideAttrs.h), for the UI: no solver needed
        nlohmann::json arr = nlohmann::json::array();
        for (int i = 0; i < oz_override::kAttrCount; ++i)
        {
            const oz_override::AttrInfo& a = oz_override::attrInfo(i);
            arr.push_back({ {"id", a.id}, {"nodeType", a.nodeType}, {"attr", a.longName}, {"name", oz_override::dynamicName(i)},
                            {"default", a.def}, {"min", a.lo}, {"max", a.hi}, {"hard", a.hard} });
        }
        setResult(MString(arr.dump().c_str()));
        return MS::kSuccess;
    }
    if (!adb.isFlagSet(kFlagJson))
    {
        MGlobal::displayError("femSetQuery: give -json (the only output format); femSetQuery -help");
        return MS::kInvalidParameter;
    }

    // Solver: a solver or a body of a solver among the objects, else the default solver
    MSelectionList sel;
    adb.getObjects(sel);
    MStringArray objects;
    for (unsigned int i = 0; i < sel.length(); ++i)
    {
        MDagPath path;
        MObject node;
        if (sel.getDagPath(i, path) == MS::kSuccess) objects.append(path.partialPathName());
        else if (sel.getDependNode(i, node) == MS::kSuccess) objects.append(MFnDependencyNode(node).name());
    }
    MString xf, sh;
    if (fem_builder::resolveSetSolver(objects, xf, sh) != MS::kSuccess)
    {
        MGlobal::displayError("femSetQuery: no solver selected, no body of a solver selected and no default solver");
        return MS::kFailure;
    }
    MSelectionList shapeSel;
    MObject shapeObj;
    if (shapeSel.add(sh) != MS::kSuccess || shapeSel.getDependNode(0, shapeObj) != MS::kSuccess)
    {
        MGlobal::displayError(MString("femSetQuery: cannot resolve ") + sh);
        return MS::kFailure;
    }

    std::string pairA, pairB;
    if (adb.isFlagSet(kFlagPair))
    {
        MString a, b;
        adb.getFlagArgument(kFlagPair, 0, a);
        adb.getFlagArgument(kFlagPair, 1, b);
        pairA = a.asChar();
        pairB = b.asChar();
    }

    oz_set_apply::SolverSnapshot snap;
    oz_set_apply::snapshotSolver(shapeObj, snap);
    std::string error;
    const nlohmann::json root = setQueryToJson(snap, xf.asChar(), sh.asChar(), pairA, pairB, error);
    if (!error.empty())
    {
        MGlobal::displayError(MString("femSetQuery: ") + error.c_str());
        return MS::kInvalidParameter;
    }
    setResult(MString(root.dump().c_str()));
    return MS::kSuccess;
}
