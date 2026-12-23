"""Builds the in-game menu's description from the engine's own list of settings."""

from __future__ import annotations

import json
import re
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ENGINE = ROOT / "shared/native/engine"
RESOURCES = (ROOT / "app/src/main/res", Path(__file__).resolve().parent / "res")
KEY = re.compile(r'key == "([A-Z][A-Z0-9_]+)"')
SWITCH = re.compile(r'key == "([A-Z][A-Z0-9_]+)"\)\s*[\w.]+ = value == "true";')


def engine_keys() -> dict[str, bool]:
    """Every key the engine reads, and whether it is an on/off switch."""
    keys: dict[str, bool] = {}
    for source in ("VirtualScreen.cpp", "LaunchSettings.cpp"):
        text = (ENGINE / source).read_text(encoding="utf-8")
        switches = set(SWITCH.findall(text))
        for key in KEY.findall(text):
            keys[key] = key in switches
    if not keys:
        raise RuntimeError("No settings found in the engine: its parser changed, update catalog.py")
    return keys


def readable(key: str) -> str:
    words = key.removeprefix("VIRTUAL_").replace("FRAMEGEN", "FRAME_GENERATION").split("_")
    return " ".join(words).capitalize()


def unescape(text: str) -> str:
    text = re.sub(r"\s+", " ", text).strip()
    text = re.sub(r"\\u([0-9a-fA-F]{4})", lambda match: chr(int(match[1], 16)), text)
    return re.sub(r"\\(.)", lambda match: "\n" if match[1] == "n" else match[1], text)


def translations() -> dict[str, dict[str, str]]:
    """Language -> string name -> text; the default language is under ''."""
    found: dict[str, dict[str, str]] = {}
    for folder in RESOURCES:
        for file in sorted(folder.glob("values*/strings.xml")):
            qualifier = file.parent.name.removeprefix("values").removeprefix("-")
            if qualifier and not re.fullmatch(r"[a-z]{2,3}", qualifier):
                continue
            strings = found.setdefault(qualifier, {})
            for node in ET.parse(file).getroot().iter("string"):
                strings[node.get("name")] = unescape("".join(node.itertext()))
    return found


def names_in(value) -> set[str]:
    if isinstance(value, str):
        return {value[1:]} if value.startswith("@") else set()
    if isinstance(value, dict):
        value = value.values()
    return set().union(*map(names_in, value)) if isinstance(value, (list, type({}.values()))) else set()


def build() -> tuple[bytes, list[str]]:
    """The menu as JSON, and what a person should know about it."""
    listed = json.loads((ENGINE / "settings.json").read_text(encoding="utf-8"))
    read, notes, groups = engine_keys(), [], []
    known = set(listed["hidden"])
    # Read by the host, not by the engine's parser.
    host = {"SCREEN_RESOLUTION"}
    for group in listed["groups"]:
        kept = []
        for setting in group["settings"]:
            known.add(setting["key"])
            if setting["key"] in read or setting["key"] in host:
                kept.append(setting)
            else:
                notes.append(f"{setting['key']} is in settings.json but the engine no longer reads it: left out")
        if kept:
            groups.append({"title": group["title"], "settings": kept})
    fresh = []
    for key, switch in read.items():
        if key in known:
            continue
        if switch:
            fresh.append({"key": key, "type": "switch", "title": readable(key)})
            notes.append(f"{key} is new: added as a switch. Give it a name in settings.json")
        else:
            notes.append(f"{key} IS NOT IN THE MENU: describe it in shared/native/engine/settings.json")
    if fresh:
        groups.append({"title": "@embed_new", "settings": fresh})
    used = names_in(groups) | {name for name in translations()[""] if name.startswith("embed_")}
    texts = {}
    for language, strings in translations().items():
        texts[language] = {name: strings[name] for name in sorted(used) if name in strings}
    missing = used - texts[""].keys()
    if missing:
        raise RuntimeError(f"settings.json names strings that do not exist: {', '.join(sorted(missing))}")
    menu = {"groups": groups, "texts": texts}
    return json.dumps(menu, ensure_ascii=False, separators=(",", ":")).encode("utf-8"), notes
