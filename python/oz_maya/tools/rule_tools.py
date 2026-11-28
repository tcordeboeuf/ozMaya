"""
rule_tools.py - Logic of the tSet rule editor (no widget): completion candidates, token classification, rule writing.

The three rules of a tSet (collisionRule, overrideRule, dampingRule) are plain strings parsed by the solver. The editor
reads the tokens and the diagnostics from `femSetQuery -json`, so what is shown is what the solver understood.
"""
import json
import re

import maya.cmds as cmds
import maya.mel as mel

from . import fem_actions

RULE_ATTRS = ("collisionRule", "overrideRule", "dampingRule")
KEYWORDS = ("@all", "@self", "@parent", "@tissues", "@bones", "@cloths")

# Token status (syntax colouring)
VALID = "valid"
UNRESOLVED = "unresolved"
INVALID = "invalid"

_SEPARATORS = " \t,"
_SET_TYPE = "tSet"
_BODY_TYPES = {"tissue": "tTissue", "bone": "tBone", "cloth": "tCloth"}   # femSetQuery body "kind" -> node type


# -----------------------------------------------------------------------
# Scene queries
# -----------------------------------------------------------------------

def query_json(solver=None):
    """
    femSetQuery -json of one solver as a dict, {} when there is no solver.
    :param solver: tSolverTransform to query (solver_of_set / override_tools.solver_of_override); None gives the default solver.
    """
    command = 'femSetQuery -json "{}";'.format(solver) if solver else "femSetQuery -json;"
    try:
        return json.loads(mel.eval(command))
    except (RuntimeError, ValueError):
        return {}


def solver_of_set(set_node):
    """Full path of the tSolverTransform reading the set (found by connection), None when the set is in no solver."""
    shape = solver_shape_of_set(set_node)
    parents = cmds.listRelatives(shape, parent=True, fullPath=True) if shape else None
    return parents[0] if parents else None


def namespace_of(name):
    """Namespace of a node name ("" for the root), without a trailing colon."""
    short = name.split("|")[-1]
    return short.rsplit(":", 1)[0] if ":" in short else ""


def solver_shape_of_set(set_node):
    """sofaSolverShape reading the set (through the master when the set is nested), None when the set is in no solver."""
    seen = []
    pending = [set_node]
    while pending:
        current = pending.pop(0)
        if current in seen:
            continue
        seen.append(current)
        if cmds.attributeQuery("oSet", node=current, exists=True):
            shapes = cmds.listConnections(current + ".oSet", source=False, destination=True, type="sofaSolverShape", shapes=True) or []
            if shapes:
                return shapes[0]
        plug = ".message"
        pending.extend(cmds.listConnections(current + plug, source=False, destination=True, type=_SET_TYPE) or [])
    return None


def solver_transform_of_shape(shape):
    parents = cmds.listRelatives(shape, parent=True) or []
    return parents[0] if parents else None


def token_name(node, set_node):
    """Name to cite `node` from a rule of `set_node`: the short name inside the namespace of the set, else the full name."""
    short = node.split("|")[-1]
    ns = namespace_of(short)
    if ns == namespace_of(set_node):
        return short.rsplit(":", 1)[-1]
    return ":" + short if ns == "" else short


def override_nodes(shape):
    """tAttributeOverride nodes wired to iOverrides of a solver shape (wiring order)."""
    if not shape:
        return []
    nodes = cmds.listConnections(shape + ".iOverrides", source=True, destination=False, type="tAttributeOverride") or []
    return list(dict.fromkeys(nodes))


def probe_transforms(shape):
    """Transforms of the tDampingProbe wired to iProbes of a solver shape (the name the solver resolves)."""
    if not shape:
        return []
    probes = cmds.listConnections(shape + ".iProbes", source=True, destination=False, type="tDampingProbe", shapes=True) or []
    result = []
    for probe in probes:
        parents = cmds.listRelatives(probe, parent=True) or []
        name = parents[0] if parents else probe
        if name not in result:
            result.append(name)
    return result


def candidate_node_types(set_node, kind, query=None):
    """
    Names offered after '@' (overrideRule / dampingRule) or after the sign (collisionRule: set and body names), with the
    node type each one designates (icons of the UI): {name: nodeType}, in order, keywords excluded.
    :param query: femSetQuery dict of the solver of the set, queried when None (collisionRule only).
    """
    names = {}
    if kind == "overrideRule":
        shape = solver_shape_of_set(set_node)
        for n in override_nodes(shape):
            names.setdefault(token_name(n, set_node), "tAttributeOverride")
        return names
    if kind == "dampingRule":
        shape = solver_shape_of_set(set_node)
        for n in probe_transforms(shape):
            names.setdefault(token_name(n, set_node), "tDampingProbe")
        return names
    if query is None:
        solver = solver_of_set(set_node)
        query = query_json(solver) if solver else {}   # a set in no solver: nothing to complete
    for s in query.get("sets", []):
        if not s.get("master") and s["name"] != set_node:
            names.setdefault(token_name(s["name"], set_node), _SET_TYPE)
    for body in query.get("bodies", []):
        body_type = _BODY_TYPES.get(body.get("kind"), "")
        for xf in body.get("transforms", []):
            names.setdefault(token_name(xf, set_node), body_type)
        for node in body.get("bodyNodes", []):
            names.setdefault(token_name(node, set_node), cmds.nodeType(node) if cmds.objExists(node) else body_type)
    return names


def body_node_type(query, transform):
    """Node type of the body (tTissue / tBone / tCloth) whose transform is given, "" when it is not a body."""
    for body in query.get("bodies", []):
        if transform in body.get("transforms", []):
            return _BODY_TYPES.get(body.get("kind"), "")
    return ""


# -----------------------------------------------------------------------
# Text: word under the cursor, completion, token appending
# -----------------------------------------------------------------------

def word_bounds(text, pos):
    """(start, end) of the token containing / touching the cursor (separators: space, tab, comma)."""
    pos = max(0, min(pos, len(text)))
    start = pos
    while start > 0 and text[start - 1] not in _SEPARATORS:
        start -= 1
    end = pos
    while end < len(text) and text[end] not in _SEPARATORS:
        end += 1
    return start, end


def completions(text, pos, kind, names):
    """
    Completion proposals for the token at the cursor.
    :param text: current rule text.
    :param pos: cursor position.
    :param kind: collisionRule, overrideRule or dampingRule.
    :param names: candidate_node_types() of the rule (no keywords, no '@').
    :return: (start, end, proposals): replacing text[start:end] by a proposal gives the completed token.
    """
    start, end = word_bounds(text, pos)
    word = text[start:pos]
    if kind == "collisionRule":
        sign = word[0] if word[:1] in ("+", "-") else ""
        stem = word[len(sign):]
        if stem.startswith("@"):
            pool = list(KEYWORDS)
        elif stem == "":
            pool = list(KEYWORDS) + list(names)
        else:
            pool = list(names)
        low = stem.lower()
        proposals = [sign + c for c in pool if c.lower().startswith(low)]
    else:
        stem = word[1:] if word.startswith("@") else word
        low = stem.lower()
        proposals = ["@" + c for c in names if c.lower().startswith(low)]
    return start, end, proposals


def apply_completion(text, start, end, proposal):
    """(new text, new cursor position) after replacing text[start:end] by the proposal."""
    return text[:start] + proposal + text[end:], start + len(proposal)


def rule_tokens_text(rule):
    """The tokens of a rule text, in order (separators: space, tab, comma)."""
    return [t for t in re.split(r"[ \t,]+", rule) if t]


def append_token(rule, name, kind="overrideRule"):
    """
    Rule text with the token citing `name` added at the end (a name already cited is not added twice).
    overrideRule / dampingRule: "@name"; collisionRule: "+name".
    """
    token = "@" + name if kind != "collisionRule" else "+" + name
    existing = rule_tokens_text(rule)
    cited = [t.lstrip("+-@") for t in existing]
    if name in cited:
        return rule
    return (rule.rstrip() + " " + token).strip()


# -----------------------------------------------------------------------
# Token classification (femSetQuery -> spans)
# -----------------------------------------------------------------------

def _diag_matches(diag, set_index, token_index, kind, atom):
    if diag.get("set") != set_index or diag.get("token") != token_index:
        return False
    message = diag.get("message", "")
    if kind == "overrideRule":
        return "overrideRule" in message or diag.get("code") == "invalid_override_token" and atom in message
    if kind == "dampingRule":
        return "dampingRule" in message or diag.get("code") == "invalid_override_token" and atom in message
    return True


def classify_tokens(query, set_node, kind, rule_text=None):
    """
    Spans of a rule coloured by status.
    :param query: femSetQuery -json dict.
    :param set_node: tSet name.
    :param kind: collisionRule, overrideRule or dampingRule.
    :param rule_text: current text, only to skip a stale answer (spans past the text are dropped).
    :return: list of dicts {begin, end, status (valid / unresolved / invalid), message, atom}.
    """
    sets = query.get("sets", [])
    index = next((i for i, s in enumerate(sets) if s["name"] == set_node), None)
    if index is None:
        return []
    info = sets[index]
    spans = []
    if kind == "collisionRule":
        tokens = info.get("tokens", [])
        diags = query.get("diagnostics", [])
        for ti, tok in enumerate(tokens):
            status, message = VALID, ""
            if tok.get("kind") == "invalid":
                status = INVALID
            for d in diags:
                if _diag_matches(d, index, ti, kind, tok.get("atom", "")):
                    message = d.get("message", "")
                    if d.get("code") in ("unresolved_token", "unknown_keyword"):
                        status = UNRESOLVED if status == VALID else status
                    break
            spans.append({"begin": tok["begin"], "end": tok["end"], "status": status, "message": message,
                          "atom": tok.get("atom", "")})
    else:
        tokens = info.get("overrideTokens" if kind == "overrideRule" else "dampingTokens", [])
        diags = query.get("overrideDiagnostics", [])
        for ti, tok in enumerate(tokens):
            if not tok.get("valid"):
                status = INVALID
            elif not tok.get("driver"):
                status = UNRESOLVED
            else:
                status = VALID
            message = ""
            for d in diags:
                if _diag_matches(d, index, ti, kind, tok.get("atom", "")):
                    message = d.get("message", "")
                    if status == VALID and d.get("code") in ("unresolved_override", "unresolved_probe", "wrong_node_type"):
                        status = UNRESOLVED
                    break
            if not message and status == VALID:
                message = "{} -> {}".format(tok.get("atom", ""), tok.get("driver", ""))
            spans.append({"begin": tok["begin"], "end": tok["end"], "status": status, "message": message,
                          "atom": tok.get("atom", "")})
    if rule_text is not None:
        spans = [s for s in spans if s["end"] <= len(rule_text)]
    return spans


# -----------------------------------------------------------------------
# Writing
# -----------------------------------------------------------------------

def read_rule(set_node, kind):
    if not cmds.attributeQuery(kind, node=set_node, exists=True):
        return ""
    return cmds.getAttr(set_node + "." + kind) or ""


def write_rule(set_node, kind, text, chunk=True):
    """setAttr of a rule in one undo chunk (chunk=False: the caller owns the chunk). Returns True when the attribute changed."""
    if read_rule(set_node, kind) == text:
        return False
    if chunk:
        cmds.undoInfo(openChunk=True, chunkName="femSetRule")
    try:
        cmds.setAttr(set_node + "." + kind, text, type="string")
    finally:
        if chunk:
            cmds.undoInfo(closeChunk=True)
    return True


def create_driver(set_node, kind, name=None):
    """
    Create a tAttributeOverride (overrideRule) on the solver of the set and return its citable name (None on failure).
    One fem command, so one undo step; the caller opens a chunk to group it with citing the node.
    A damping probe is pinned to the bone, so it is created from the selection (override_tools.create_damping_probe), not here.
    """
    shape = solver_shape_of_set(set_node)
    if not shape or kind != "overrideRule":
        return None
    solver = solver_transform_of_shape(shape)
    command = "fem -attributeOverride"
    if name:
        command += ' -name "{}"'.format(name)
    ok, node = fem_actions._eval_fem('{} "{}";'.format(command, solver))
    return token_name(node, set_node) if ok and node else None


def add_driver_to_rule(set_node, kind, name, chunk=True):
    """Cite `name` in the rule (undoable, own chunk unless chunk=False). Returns the new text."""
    text = append_token(read_rule(set_node, kind), name, kind)
    write_rule(set_node, kind, text, chunk)
    return text
