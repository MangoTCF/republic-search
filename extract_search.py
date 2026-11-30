#!/usr/bin/env python3
"""Resolve the stock object lists, name fields and camera navigation."""
import argparse
from pathlib import Path
import re
import struct

from capstone import x86_const as x
from extract_gui import Image, require


def extract(game):
    image = Image(game / "SOVIET64.exe", [3])
    list_owner = image.find("stock list source",
        "40 53 55 48 81 ec a8 00 00 00 8b 81 6c cd 00 00 48 8b e9 0f 29 74 24 60")
    window_owner = image.find("stock object window",
        "48 8b c4 55 53 41 55 41 56 41 57 48 8d a8 28 fb ff ff 48 81 ec b0 05 00 00")
    guards = []
    values = {}

    def locate(name, pattern, owner):
        address = image.find(name, pattern, owner)
        guards.append((address, image.code_slice(address, len(pattern.split()))))
        return address

    def member(name, address, mnemonic, register):
        values[name] = image.displacement(address, mnemonic, 1, register)

    buildings = locate("world buildings",
        "48 8b 85 ?? ?? ?? ?? 48 2b 85 ?? ?? ?? ?? 48 c1 f8 03 48 85 c0 0f 84 ?? ?? ?? ?? 8b ce 0f 1f 40 00", list_owner)
    vehicles = locate("world vehicles",
        "48 8b 85 ?? ?? ?? ?? 44 8b fe 48 2b 85 ?? ?? ?? ?? 48 c1 f8 03 48 85 c0 0f 84 ?? ?? ?? ??", list_owner)
    for name, start, offset in (("buildings", buildings, 7), ("vehicles", vehicles, 10)):
        member(name, start + offset, "sub", x.X86_REG_RBP)
        require(image.displacement(start, "mov", 1, x.X86_REG_RBP) == values[name] + 8,
                f"{name} are not held in a contiguous pointer vector")

    name_call = locate("building display name",
        "49 8b 96 40 02 00 00 41 b1 01 41 b8 00 01 00 00 44 88 6c 24 20 49 8b cf e8 ?? ?? ?? ?? 49 63 8e",
        window_owner)
    values["building_name"] = image.target(name_call + 24, "call")
    names = locate("building model name ID",
        "8b 90 ?? ?? ?? ?? 49 8d b6 5c 18 01 00 48 8d 0d ?? ?? ?? ?? 85 d2 0f 88 ?? ?? ?? ?? 8b bd 10 01 00 00 85 ff 75 44",
        values["building_name"])
    # The stock name formatter reads a variant ID and the base ID four bytes earlier.
    member("building_model", names, "mov", x.X86_REG_RAX)
    values["building_model"] -= 4
    stock_list = image.find("stock list window",
        "40 55 41 54 41 55 41 56 41 57 48 8d ac 24 00 ed ff ff b8 00 14 00 00 e8 ?? ?? ?? ?? 48 2b e0")
    type_at = locate("building type field",
        "48 8b 81 ?? ?? ?? ?? 44 8b 80 ?? ?? ?? ?? 44 89 45 a0", stock_list)
    member("building_definition", type_at, "mov", x.X86_REG_RCX)
    member("building_type", type_at + 7, "mov", x.X86_REG_RAX)
    vehicle_call = locate("vehicle display name",
        "49 8b b6 40 02 00 00 41 b8 00 01 00 00 48 8b d6 49 8b cf e8 ?? ?? ?? ?? 4d 63 8e",
        window_owner)
    values["vehicle_name"] = image.target(vehicle_call + 19, "call")
    scratch = locate("stock object name buffer",
        "48 8d 99 ?? ?? ?? ?? 49 63 f0 48 8b f9 74 ?? 48 81 c2 ?? ?? ?? ??",
        values["vehicle_name"])
    member("name_buffer", scratch, "lea", x.X86_REG_RCX)
    locate("vehicle display name return",
        "48 8b 74 24 38 48 8b c3 48 8b 5c 24 30 48 83 c4 20 5f c3",
        values["vehicle_name"])
    vehicle_fields = locate("vehicle model definition",
        "48 8b 82 ?? ?? ?? ?? 48 8d 0d ?? ?? ?? ?? 48 85 c0 74 ?? 8b 90 ?? ?? ?? ?? eb ?? ba",
        values["vehicle_name"])
    member("vehicle_definition", vehicle_fields, "mov", x.X86_REG_RDX)
    member("vehicle_model", vehicle_fields + 19, "mov", x.X86_REG_RAX)
    vehicle_type = locate("vehicle transport type",
        "49 8b 14 f8 48 8b 8a 48 17 00 00 8b 81 ?? ?? ?? ?? 83 f8 07",
        list_owner)
    member("vehicle_type", vehicle_type + 11, "mov", x.X86_REG_RCX)
    focus = locate("object camera action",
        "45 8b 86 48 02 00 00 49 8b cf 49 8b 96 40 02 00 00 e8 ?? ?? ?? ?? eb ??",
        window_owner)
    values["focus"] = image.target(focus + 17, "call")
    return values, guards, category_names(image)


def category_names(image):
    # Recover stock $TYPE_* parser branches, which write the same type field
    # regardless of the model name or a player's custom building name.
    branch = re.compile(rb"\x48\x8d\x15(.{4})\x48\x8d\x8d\x50\x4c\x00\x00"
                        rb"\xe8.{4}\x85\xc0\x75.((?:\xc7\x85\x18\x1e\x00\x00)|"
                        rb"(?:\xb8))(.{4})", re.DOTALL)
    labels = {}
    for hit in branch.finditer(image.code_bytes):
        target = image.code_start + hit.start() + 7 + struct.unpack("<i", hit[1])[0]
        token = image.pe.get_data(target, 96).split(b"\0", 1)[0]
        if not re.fullmatch(rb"\$TYPE_[A-Z0-9_]+", token):
            continue
        kind = struct.unpack("<I", hit[3])[0]
        if hit[2] == b"\xb8" and image.code_bytes[hit.end():hit.end() + 6] != b"\x89\x85\x18\x1e\x00\x00":
            continue
        if kind < 256:
            labels.setdefault(kind, token[6:].decode().replace("_", " ").lower())
    require("construction office" in labels.values() and len(labels) > 55,
            "could not recover the building type names")
    # Four cases reuse registers initialized by the stock parser. Keep their
    # known numeric values from the same type table.
    labels.update({0: "cargo station", 1: "passenger station", 4: "school", 5: "storage"})
    aliases = {
        "living": "residence residential housing living",
        "construction office rail": "rail construction office",
        "roaddepo": "road depot",
        "raildepo": "rail train depot",
        "powerplant": "power plant",
        "customhouse": "customs house",
        "cityhall": "city hall town hall",
        "firestation": "fire station",
        "kino": "cinema",
    }
    labels = {number: aliases.get(label, label) for number, label in labels.items()}
    return labels


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path)
    parser.add_argument("header", type=Path)
    args = parser.parse_args()
    values, guards, categories = extract(args.game)
    lines = ["#pragma once", "namespace stock_search {"]
    lines += [f"inline constexpr unsigned {name} = 0x{value:x};" for name, value in values.items()]
    lines += ["struct Guard { unsigned rva, size; const unsigned char* bytes; };"]
    for i, (rva, data) in enumerate(guards):
        lines.append(f"inline constexpr unsigned char bytes{i}[] = {{" + ", ".join(hex(b) for b in data) + "};")
    lines.append("inline constexpr Guard guards[] = {")
    lines += [f"    {{0x{rva:x}, sizeof(bytes{i}), bytes{i}}}," for i, (rva, _) in enumerate(guards)]
    lines += ["};", "inline constexpr const wchar_t* buildingCategories[] = {"]
    lines += [f'    L"{categories.get(i, "")}",' for i in range(max(categories) + 1)]
    lines += ["};", "}"]
    args.header.write_text("\n".join(lines) + "\n")
    print(f"Search profile resolves {len(values)} addresses and fields, and {len(categories)} building types.")


if __name__ == "__main__":
    main()
