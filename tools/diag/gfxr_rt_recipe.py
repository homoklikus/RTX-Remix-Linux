#!/usr/bin/env python3
"""Extracts the ray tracing pipelines of the first VkDevice of a GFXReconstruct capture into a
renderer-independent recipe for tools/native/tests/rt_pipeline_leak_repro.cpp (stage 6 memory study).

Input: JSON lines from `gfxrecon-convert --format jsonl --include-binaries` (shader modules as
separate .bin files). Output directory: recipe.txt plus the SPIR-V of every module used:
  DSL <id> <flags> <bindingCount> {<binding> <type> <count> <stageFlags> <bindingFlags> <immutableSamplers 0|1>}...
  PL <id> <setLayoutCount> <dsl ids...> <rangeCount> {<stageFlags> <offset> <size>}...
  MOD <id> <file>
  PIPE <flags> <layout id> <maxRecursion> <stageCount> {<stage> <module id> <name>}... <groupCount> {<type> <general> <closestHit> <anyHit> <intersection>}...
The capture-replay flag that the capture layer adds to ray tracing pipelines is removed.
Usage: gfxr_rt_recipe.py <capture.jsonl> <out dir>
"""
import json
import os
import shutil
import sys

src, out = sys.argv[1:3]
base = os.path.dirname(os.path.abspath(src))
os.makedirs(out, exist_ok=True)


def num(v):
    if isinstance(v, int):
        return v
    if isinstance(v, str):
        return int(v, 16) if v.startswith("0x") else int(v)
    return 0


ENUMS = {
    "VK_DESCRIPTOR_TYPE_SAMPLER": 0, "VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER": 1, "VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE": 2,
    "VK_DESCRIPTOR_TYPE_STORAGE_IMAGE": 3, "VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER": 4, "VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER": 5,
    "VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER": 6, "VK_DESCRIPTOR_TYPE_STORAGE_BUFFER": 7, "VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC": 8,
    "VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC": 9, "VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT": 10,
    "VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR": 1000150000,
    "VK_SHADER_STAGE_RAYGEN_BIT_KHR": 0x100, "VK_SHADER_STAGE_ANY_HIT_BIT_KHR": 0x200, "VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR": 0x400,
    "VK_SHADER_STAGE_MISS_BIT_KHR": 0x800, "VK_SHADER_STAGE_INTERSECTION_BIT_KHR": 0x1000, "VK_SHADER_STAGE_CALLABLE_BIT_KHR": 0x2000,
    "VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR": 0, "VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR": 1,
    "VK_RAY_TRACING_SHADER_GROUP_TYPE_PROCEDURAL_HIT_GROUP_KHR": 2,
}
CAPTURE_REPLAY = 0x00080000

dsl, pl, mods, pipes = {}, {}, {}, []
device = None
for line in open(src):
    d = json.loads(line)
    f = d.get("function")
    if not f:
        continue
    a = f.get("args", {})
    name = f["name"]
    if name == "vkCreateDevice":
        if device is None:
            device = a["pDevice"]
        continue
    if device is None or a.get("device") != device:
        continue
    if name == "vkCreateDescriptorSetLayout":
        ci = a["pCreateInfo"]
        flags = []
        p = ci.get("pNext")
        while p:
            if p.get("sType") == "VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO":
                flags = [num(x) for x in p.get("pBindingFlags") or []]
            p = p.get("pNext")
        binds = []
        for i, b in enumerate(ci.get("pBindings") or []):
            binds.append((b["binding"], ENUMS.get(b["descriptorType"], b["descriptorType"]), b["descriptorCount"],
                          num(b["stageFlags"]), flags[i] if i < len(flags) else 0, 1 if b.get("pImmutableSamplers") else 0))
        dsl[a["pSetLayout"]] = (num(ci["flags"]), binds)
    elif name == "vkCreatePipelineLayout":
        ci = a["pCreateInfo"]
        pl[a["pPipelineLayout"]] = (ci.get("pSetLayouts") or [],
                                    [(num(r["stageFlags"]), r["offset"], r["size"]) for r in ci.get("pPushConstantRanges") or []])
    elif name == "vkCreateShaderModule":
        mods[a["pShaderModule"]] = a["pCreateInfo"]["pCode"]
    elif name == "vkCreateRayTracingPipelinesKHR":
        for ci in a["pCreateInfos"]:
            stages = [(ENUMS[s["stage"]], s["module"], s["pName"]) for s in ci["pStages"]]
            groups = [(ENUMS[g["type"]], g["generalShader"], g["closestHitShader"], g["anyHitShader"], g["intersectionShader"]) for g in ci["pGroups"]]
            pipes.append((num(ci["flags"]) & ~CAPTURE_REPLAY, ci["layout"], ci["maxPipelineRayRecursionDepth"], stages, groups))

used_pl = {p[1] for p in pipes}
used_dsl = {s for l in used_pl for s in pl[l][0]}
used_mod = {s[1] for p in pipes for s in p[3]}
with open(os.path.join(out, "recipe.txt"), "w") as r:
    for i in sorted(used_dsl):
        fl, binds = dsl[i]
        r.write(f"DSL {i} {fl} {len(binds)} " + " ".join(" ".join(str(x) for x in b) for b in binds) + "\n")
    for i in sorted(used_pl):
        sets, ranges = pl[i]
        r.write(f"PL {i} {len(sets)} " + " ".join(str(s) for s in sets) + f" {len(ranges)} " + " ".join(" ".join(str(x) for x in rg) for rg in ranges) + "\n")
    for i in sorted(used_mod):
        fn = f"module_{i}.spv"
        shutil.copyfile(os.path.join(base, mods[i]), os.path.join(out, fn))
        r.write(f"MOD {i} {fn}\n")
    for fl, layout, rec, stages, groups in pipes:
        r.write(f"PIPE {fl} {layout} {rec} {len(stages)} " + " ".join(f"{s[0]} {s[1]} {s[2]}" for s in stages) +
                f" {len(groups)} " + " ".join(" ".join(str(x) for x in g) for g in groups) + "\n")
print(f"device {device}: {len(pipes)} ray tracing pipelines, {len(used_mod)} modules "
      f"({sum(os.path.getsize(os.path.join(out, f'module_{i}.spv')) for i in used_mod) // 1024} KiB SPIR-V), "
      f"{len(used_pl)} pipeline layouts, {len(used_dsl)} set layouts")
