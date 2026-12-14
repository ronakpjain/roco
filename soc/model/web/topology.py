"""Extract static port and assignment connectivity from Verilator's elaborated AST."""
from collections import defaultdict
import json
from pathlib import Path

tree = json.loads(Path("build/tree/Vrtl.tree.json").read_text())
modules = {m["addr"]: m for m in tree["modulesp"]}
names = {}
edges = defaultdict(set)
directions = {}
instances = {}


def index(name):
    return names.setdefault(name, len(names))


def refs(nodes, write=False):
    for node in nodes:
        if node["type"] == "VARREF":
            if (node.get("access") == "WR") == write:
                yield node["name"]
        else:
            for value in node.values():
                if isinstance(value, list):
                    yield from refs(value, write)


def descend(module, scope):
    instances[scope] = module["origName"]
    prefix = scope + "."
    for node in module.get("stmtsp", []):
        if node["type"] == "VAR" and node.get("direction") in ("INPUT", "OUTPUT", "INOUT"):
            directions[index(prefix + node["name"])] = node["direction"]

    def visit(node, guards, path):
        kind = node["type"]
        if kind == "CELL":
            child = path + "." + node["name"]
            for pin in node.get("pinsp", []):
                port = index(child + "." + pin["name"])
                expr = pin.get("exprp", [])
                for signal in refs(expr):
                    edges[port].add(index(prefix + signal))
                for signal in refs(expr, True):
                    edges[index(prefix + signal)].add(port)
            descend(modules[node["modp"]], child)
            return
        if kind in ("ASSIGN", "ASSIGNDLY", "ASSIGNW"):
            sources = guards | set(refs(node.get("rhsp", []))) | set(refs(node.get("lhsp", [])))
            for dst in refs(node.get("lhsp", []), True):
                edges[index(prefix + dst)].update(index(prefix + src) for src in sources)
            return
        if kind in ("IF", "CASE", "CASEITEM", "CASEX", "CASEZ"):
            for field in ("condp", "exprp", "condsp"):
                guards = guards | set(refs(node.get(field, [])))
        if kind == "BEGIN" and node.get("name"):
            path += "." + node["name"]
        for value in node.values():
            if isinstance(value, list):
                for sub in value:
                    visit(sub, guards, path)

    for node in module.get("stmtsp", []):
        visit(node, set(), scope)


descend(tree["modulesp"][0], "rtl")
graph = dict(names=[n.removeprefix("rtl.") if n.count(".") > 1
                    else "TOP." + n for n in names],
             input={k: sorted(v) for k, v in edges.items()}, direction=directions,
             modules={k.removeprefix("rtl."): v for k, v in instances.items()})
Path("build/web/topology.json").write_text(json.dumps(graph, separators=(",", ":")))
