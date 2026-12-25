#!/usr/bin/env python3
"""Aggregate recorded PSO coverage CSVs into the compiled-in static cache.

Inputs are CSV files or folders to scan recursively, so this can be pointed
straight at the cache dir where per-session pso_misses_<timestamp>.csv files
land. Rows with a zero vsHash (unresolvable runtime hcg-HLSL shaders) or a
non-1 sampleCount (MSAA forced off at runtime) are dropped, both from new CSV
rows and from entries already in the output header.
"""
import argparse
import csv
import re
import sys
from pathlib import Path

# NRI enum value -> name (small, stable enums). Format is large, so an unlisted
# value is emitted as static_cast<nri::Format>(N) instead.
ENUMS = {
    "BlendFactor": {0: "ZERO", 1: "ONE", 2: "SRC_COLOR",
                    3: "ONE_MINUS_SRC_COLOR", 4: "DST_COLOR",
                    5: "ONE_MINUS_DST_COLOR", 6: "SRC_ALPHA",
                    7: "ONE_MINUS_SRC_ALPHA", 8: "DST_ALPHA",
                    9: "ONE_MINUS_DST_ALPHA", 10: "CONSTANT_COLOR",
                    11: "ONE_MINUS_CONSTANT_COLOR", 12: "CONSTANT_ALPHA",
                    13: "ONE_MINUS_CONSTANT_ALPHA", 14: "SRC_ALPHA_SATURATE"},
    "BlendOp": {0: "ADD", 1: "SUBTRACT", 2: "REVERSE_SUBTRACT", 3: "MIN",
                4: "MAX"},
    "CullMode": {0: "NONE", 1: "FRONT", 2: "BACK"},
    "FillMode": {0: "SOLID", 1: "WIREFRAME"},
    "CompareOp": {0: "NONE", 1: "ALWAYS", 2: "NEVER", 3: "EQUAL",
                  4: "NOT_EQUAL", 5: "LESS", 6: "LESS_EQUAL", 7: "GREATER",
                  8: "GREATER_EQUAL"},
    "StencilOp": {0: "KEEP", 1: "ZERO", 2: "REPLACE", 3: "INCREMENT_AND_CLAMP",
                  4: "DECREMENT_AND_CLAMP", 5: "INVERT",
                  6: "INCREMENT_AND_WRAP", 7: "DECREMENT_AND_WRAP"},
    "Topology": {0: "POINT_LIST", 1: "LINE_LIST", 2: "LINE_STRIP",
                 3: "TRIANGLE_LIST", 4: "TRIANGLE_STRIP"},
    # Common formats BD actually targets; anything else falls back to a cast.
    "Format": {0: "UNKNOWN", 1: "R8_UNORM", 9: "BGRA8_UNORM",
               11: "RGBA8_UNORM", 21: "RG16_UNORM", 25: "RG16_SFLOAT",
               26: "RGBA16_UNORM", 30: "RGBA16_SFLOAT", 33: "R32_SFLOAT",
               36: "RG32_SFLOAT", 42: "RGBA32_SFLOAT", 106: "D32_SFLOAT",
               108: "D32_SFLOAT_S8_UINT"},
}


def enum(kind, value):
    name = ENUMS.get(kind, {}).get(value)
    return f"nri::{kind}::{name}" if name else f"static_cast<nri::{kind}>({value})"


# (csv column, cpp field, kind, default). kind drives formatting + the
# emit-only-if-non-default check (matches PipelineState's member initializers).
FIELDS = [
    ("instancing", "instancing", "bool", 0),
    ("zEnable", "zEnable", "bool", 1),
    ("zWriteEnable", "zWriteEnable", "bool", 1),
    ("stencilEnable", "stencilEnable", "bool", 0),
    ("stencilTwoSided", "stencilTwoSided", "bool", 0),
    ("srcBlend", "srcBlend", "BlendFactor", 1),
    ("destBlend", "destBlend", "BlendFactor", 0),
    ("cullMode", "cullMode", "CullMode", 0),
    ("fillMode", "fillMode", "FillMode", 0),
    ("frontCounterClockwise", "frontCounterClockwise", "bool", 0),
    ("zFunc", "zFunc", "CompareOp", 5),
    ("stencilFunc", "stencilFunc", "CompareOp", 1),
    ("stencilFail", "stencilFail", "StencilOp", 0),
    ("stencilZFail", "stencilZFail", "StencilOp", 0),
    ("stencilPass", "stencilPass", "StencilOp", 0),
    ("stencilFuncCCW", "stencilFuncCCW", "CompareOp", 1),
    ("stencilFailCCW", "stencilFailCCW", "StencilOp", 0),
    ("stencilZFailCCW", "stencilZFailCCW", "StencilOp", 0),
    ("stencilPassCCW", "stencilPassCCW", "StencilOp", 0),
    ("stencilMask", "stencilMask", "hex", 255),
    ("stencilWriteMask", "stencilWriteMask", "hex", 255),
    ("stencilRef", "stencilRef", "int", 0),
    ("alphaBlendEnable", "alphaBlendEnable", "bool", 0),
    ("blendOp", "blendOp", "BlendOp", 0),
    ("slopeScaledDepthBias", "slopeScaledDepthBias", "float", 0.0),
    ("depthBias", "depthBias", "int", 0),
    ("srcBlendAlpha", "srcBlendAlpha", "BlendFactor", 1),
    ("destBlendAlpha", "destBlendAlpha", "BlendFactor", 0),
    ("blendOpAlpha", "blendOpAlpha", "BlendOp", 0),
    ("colorWriteEnable", "colorWriteEnable", "hex", 15),
    ("primitiveTopology", "primitiveTopology", "Topology", 3),
    ("vertexStrides", "vertexStrides", "strides", None),
    ("renderTargetFormat", "renderTargetFormat", "Format", 0),
    ("depthStencilFormat", "depthStencilFormat", "Format", 0),
    ("sampleCount", "sampleCount", "int", 1),
    ("alphaTest", "alphaTest", "bool", 0),
    # Hashed PS-swap variant. Absent from CSVs written before this column
    # existed; a missing column reads as the default (false), matching the old
    # behavior of emitting only the normal-draw variant.
    ("occlusionCounting", "occlusionCounting", "bool", 0),
]


def emit_line(row):
    parts = [f".vertexShader = reinterpret_cast<GuestShader*>(0x{int(row['vsHash'], 16):016X})"]
    ps = int(row["psHash"], 16)
    if ps:
        parts.append(f".pixelShader = reinterpret_cast<GuestShader*>(0x{ps:016X})")
    parts.append(f".vertexDeclaration = reinterpret_cast<GuestVertexDeclaration*>(0x{int(row['declHash'], 16):016X})")

    for col, field, kind, default in FIELDS:
        raw = row.get(col)
        if raw is None or raw == "":
            continue  # column absent (CSV predates this field) -> default
        if kind == "strides":
            strides = [int(x) for x in raw.split("|")]
            last = max((i for i, v in enumerate(strides) if v), default=-1)
            if last >= 0:
                parts.append(f".{field} = {{" + ", ".join(str(v) for v in strides[: last + 1]) + "}")
        elif kind == "float":
            val = float(raw)
            if val != default:
                parts.append(f".{field} = {val}f")
        else:
            val = int(raw)
            if val == default:
                continue
            if kind == "bool":
                parts.append(f".{field} = {'true' if val else 'false'}")
            elif kind == "hex":
                parts.append(f".{field} = 0x{val:X}")
            elif kind == "int":
                parts.append(f".{field} = {val}")
            else:  # enum kind
                parts.append(f".{field} = {enum(kind, val)}")

    return "{ " + ", ".join(parts) + " },"


# Substrings marking a dead header entry. New rows are filtered earlier from
# parsed CSV values; this scrubs entries already in the header.
DEAD_VERTEX_SHADER = ".vertexShader = reinterpret_cast<GuestShader*>(0x0000000000000000)"
DEAD_SAMPLE_COUNT = ".sampleCount = "

# One entry on any number of lines. The only nested braces are vertexStrides.
ENTRY = re.compile(r"[{]([^{}]*(?:[{][^{}]*[}][^{}]*)*)[}],")


def is_dead_entry(entry):
    return DEAD_VERTEX_SHADER in entry or DEAD_SAMPLE_COUNT in entry


def read_existing_entries(path):
    """Return the PSO entries already in an output header, one line each.

    Re-running accumulates coverage instead of replacing it. The emit is
    deterministic from the dedup key, so deduping at the emitted-line level is
    equivalent to deduping the source rows. The checked in header is wrapped by
    clang-format, so each entry is put back into the form emit_line gives it.
    """
    entries = set()
    try:
        with open(path) as fh:
            text = fh.read()
    except FileNotFoundError:
        return entries
    for match in ENTRY.finditer(text):
        body = " ".join(match[1].split()).replace(" *>", "*>")
        entry = "{ " + body + " },"
        if not is_dead_entry(entry):
            entries.add(entry)
    return entries


def collect_csvs(inputs):
    files = []
    for raw in inputs:
        p = Path(raw)
        if p.is_dir():
            found = sorted(p.rglob("*.csv"))
            if not found:
                sys.stderr.write(f"warning: no .csv files under {p}\n")
            files.extend(found)
        elif p.is_file():
            files.append(p)
        else:
            sys.stderr.write(f"warning: skipping missing path {p}\n")
    return files


def main():
    ap = argparse.ArgumentParser(description="Aggregate PSO coverage CSVs into the static cache header fragment.")
    ap.add_argument("csv", nargs="+",
                    help="recorded pso_misses_*.csv / pso_cache.csv file(s), or "
                         "folder(s) to scan recursively for *.csv")
    ap.add_argument("-o", "--output", help="output .h fragment (default: stdout)")
    ap.add_argument("--replace", action="store_true",
                    help="regenerate from the given CSVs only, discarding any "
                         "entries already in the -o file (default: accumulate)")
    args = ap.parse_args()

    csv_files = collect_csvs(args.csv)
    if not csv_files:
        sys.stderr.write("error: no input CSV files found\n")
        sys.exit(1)

    # Dedup key: everything that identifies a pipeline (skip diagnostics).
    pso_cols = ["vsHash", "psHash", "declHash"] + [f[0] for f in FIELDS]
    seen = {}
    for path in csv_files:
        with open(path, newline="") as fh:
            rows = csv.DictReader(fh)
            if "frontCounterClockwise" not in (rows.fieldnames or []):
                sys.exit(f"error: {path} predates the NRI enum values")
            for row in rows:
                if not row.get("vsHash"):
                    continue
                if int(row["vsHash"], 16) == 0:
                    continue  # unresolvable runtime hcg-HLSL shader
                sample_count = row.get("sampleCount")
                if sample_count and int(sample_count) != 1:
                    continue  # MSAA forced off at runtime; stale seed row
                seen.setdefault(tuple(row.get(c, "") for c in pso_cols), row)

    new_entries = {emit_line(r) for r in seen.values()}
    existing = (read_existing_entries(args.output)
                if args.output and not args.replace else set())
    entries = sorted(new_entries | existing)
    header = (
        f"// {len(entries)} pipeline(s)\n"
    )
    out = header + "".join(e + "\n" for e in entries)

    if args.output:
        with open(args.output, "w", newline="\n") as fh:
            fh.write(out)
        kept = len(existing)
        added = len(entries) - kept
        sys.stderr.write(
            f"read {len(csv_files)} CSV file(s); wrote {len(entries)} "
            f"pipeline(s) to {args.output} ({added} new, {kept} kept from "
            f"existing)\n")
    else:
        sys.stdout.write(out)


if __name__ == "__main__":
    main()
