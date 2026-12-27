#!/usr/bin/env python3
"""Makes texture_load_*_scaled_image_cs.h from texture_load_*_scaled_cs.h: the same load shader, writing into an image.

Only the two stores of four texels change. The byte offset of a texel is made from host_offset and host_pitch as before.
With a pitch of 65536 it holds the place in the image: x is (offset & 0xFFFF) / 4 and y is offset / 65536. The image is a
2D r32ui storage image at the place of the destination buffer (set 0, binding 0).

Usage: texture-load-to-image.py <folder of the headers>. Needs spirv-dis, spirv-as and spirv-val."""
import pathlib
import re
import struct
import subprocess
import sys

folder = pathlib.Path(sys.argv[1])
SHADERS = {"32bpb": "32BPB", "depth_unorm": "DepthUnorm", "depth_float": "DepthFloat"}


def run(tool, data, *arguments):
    done = subprocess.run([tool, *arguments, "-"], input=data, capture_output=True)
    if done.returncode:
        raise SystemExit(f"{tool}: {done.stderr.decode()}")
    return done.stdout


def one(pattern, text):
    found = re.findall(pattern, text, re.M)
    if len(found) != 1:
        raise SystemExit(f"{pattern}: {len(found)} times")
    return found[0]


for name, constant in SHADERS.items():
    header = (folder / f"texture_load_{name}_scaled_cs.h").read_text()
    words = re.findall(r"0x[0-9A-Fa-f]{8}", header[header.index("{"):header.rindex("}")])
    text = run("spirv-dis", b"".join(struct.pack("<I", int(x, 16)) for x in words), "--no-color", "--raw-id").decode()
    dest = one(r"OpDecorate %(\d+) DescriptorSet 0$", text)
    pointer = one(rf"%{dest} = OpVariable %(\d+) Uniform$", text)
    block = one(rf"%{pointer} = OpTypePointer Uniform %(\d+)$", text)
    uint = one(r"%(\d+) = OpTypeInt 32 0$", text)
    uint2, uint4 = (one(rf"%(\d+) = OpTypeVector %{uint} {n}$", text) for n in (2, 4))
    lines = [x for x in text.splitlines() if not re.search(rf"%{block}\b(?! = )|%{block} = |%{pointer} = |%{dest} = ", x)]
    out, stores, variables = [], 0, []
    chains = {m[0]: m[1] for m in re.findall(rf"%(\d+) = OpAccessChain %\d+ %{dest} %\d+ %(\d+)$", text, re.M)}
    if len(chains) != 2:
        raise SystemExit(f"{name}: {len(chains)} places in the destination")
    for line in lines:
        if "OpFunction " in line:
            out += [f"%img = OpTypeImage %{uint} 2D 0 0 0 2 R32ui", "%pimg = OpTypePointer UniformConstant %img",
                    f"%{dest} = OpVariable %pimg UniformConstant"]
            out += [f"%k{n} = OpConstant %{uint} {n}" for n in (0, 1, 2, 3, 12, 4095)]
        store = re.fullmatch(r"\s*OpStore %(\d+) %(\d+)", line)
        if store and store[1] in chains:
            s, index, value = stores, chains[store[1]], store[2]
            stores += 1
            out += [f"%i{s} = OpLoad %img %{dest}", f"%y{s} = OpShiftRightLogical %{uint} %{index} %k12",
                    f"%q{s} = OpBitwiseAnd %{uint} %{index} %k4095", f"%x{s} = OpShiftLeftLogical %{uint} %q{s} %k2"]
            for k in range(4):
                out += [f"%x{s}_{k} = OpBitwiseOr %{uint} %x{s} %k{k}",
                        f"%c{s}_{k} = OpCompositeConstruct %{uint2} %x{s}_{k} %y{s}",
                        f"%v{s}_{k} = OpVectorShuffle %{uint4} %{value} %{value} {k} {k} {k} {k}",
                        f"OpImageWrite %i{s} %c{s}_{k} %v{s}_{k}"]
        elif not re.match(rf"\s*%({'|'.join(chains)}) = OpAccessChain", line):
            out.append(line)
    if stores != 2:
        raise SystemExit(f"{name}: {stores} stores")
    binary = run("spirv-as", "\n".join(out).encode(), "--preserve-numeric-ids", "--target-env", "vulkan1.0", "-o", "-")
    run("spirv-val", binary, "--target-env", "vulkan1.0")
    words = [f"0x{x:08X}" for x in struct.unpack(f"<{len(binary) // 4}I", binary)]
    rows = "".join("    " + ", ".join(words[i:i + 8]) + ",\n" for i in range(0, len(words), 8))
    file = f"texture_load_{name}_scaled_image_cs.h"
    head = header[:header.index("// Generated")].replace(f"texture_load_{name}_scaled_cs.h", file)
    (folder / file).write_text(f"{head}// Made by tools/texture-load-to-image.py from texture_load_{name}_scaled_cs.h.\n"
                               f"const u32 kTextureLoad{constant}ScaledImageCS[] = {{\n{rows}}};\n")
    print(file, len(words), "words")
