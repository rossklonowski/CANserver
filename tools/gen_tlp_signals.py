#!/usr/bin/env python3
"""Generate compact CANserver decode tables from the tesLAX 3/Y .tlp preset.

The .tlp file is raw-deflate JSON (zlib wbits -15), not a DBC. This script
extracts Standard (non-JS) signals for the SoftAP dashboard and writes:

  - CANserver sketch PROGMEM C tables
  - JSON/JS catalogs of TLP signal names for the UI picker

Re-run after the .tlp changes:

  python3 tools/gen_tlp_signals.py
"""

from __future__ import annotations

import argparse
import json
import math
import sys
import zlib
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_TLP = REPO_ROOT / "3  Y EVs 2017+.tlp"
SKETCH_DIR = REPO_ROOT / "CANserver-master" / "CANserver-master" / "CANserver"
DEFAULT_HEADER = SKETCH_DIR / "tlpSignals.generated.h"
DEFAULT_SOURCE = SKETCH_DIR / "tlpSignals.generated.cpp"
DEFAULT_JSON = SKETCH_DIR / "data" / "tlpSignals.generated.json"
DEFAULT_JS = SKETCH_DIR / "data" / "tlpSignals.generated.js"

TLP_FLAG_SIGNED = 0x01
TLP_FLAG_LITTLE_ENDIAN = 0x02
TLP_FLAG_HAS_MUX = 0x04

# SoftAP dashboard / UI picker metrics. Decode params always come from the TLP.
# can_id pins duplicate TLP names (DIR_torqueActual also exists on 0x108).
DASHBOARD_METRICS: list[dict[str, Any]] = [
    {"tlp_name": "BMS_packVoltage", "can_id": 0x132, "metric": "battVolts", "refresh_key": "battVolts", "dest": "TLP_DEST_BATT_VOLTS"},
    {"tlp_name": "BMS_packCurrentFiltered", "can_id": 0x132, "metric": "battAmps", "refresh_key": "battAmps", "dest": "TLP_DEST_BATT_AMPS"},
    {"tlp_name": "DIR_torqueActual", "can_id": 0x1D8, "metric": "rearTorque", "refresh_key": "rearTorque", "dest": "TLP_DEST_REAR_TORQUE"},
    {"tlp_name": "PCS_chgInputVoltage", "can_id": 0x264, "metric": "chargeLineVoltage", "refresh_key": "chargeLineVoltage", "dest": "TLP_DEST_CHARGE_LINE_VOLTAGE"},
    {"tlp_name": "PCS_chgLineCurrent", "can_id": 0x264, "metric": "chargeLineCurrent", "refresh_key": "chargeLineCurrent", "dest": "TLP_DEST_CHARGE_LINE_CURRENT"},
    {"tlp_name": "PCS_chgInputPower", "can_id": 0x264, "metric": "chargeLinePower", "refresh_key": "chargeLinePower", "dest": "TLP_DEST_CHARGE_LINE_POWER"},
    {"tlp_name": "BMS_socUI", "can_id": 0x292, "metric": "socAVE", "refresh_key": "socAVE", "dest": "TLP_DEST_SOC_UI"},
    {"tlp_name": "BMS_socBattTempPct", "can_id": 0x292, "metric": "battTempPct", "refresh_key": "battTempPct", "dest": "TLP_DEST_BATT_TEMP_PCT"},
    {"tlp_name": "BMS_minPackTemperature", "can_id": 0x312, "metric": "minBattTemp", "refresh_key": "minBattTemp", "dest": "TLP_DEST_MIN_BATT_TEMP"},
    {"tlp_name": "BMS_maxPackTemperature", "can_id": 0x312, "metric": "maxBattTemp", "refresh_key": "maxBattTemp", "dest": "TLP_DEST_MAX_BATT_TEMP"},
    {"tlp_name": "BMS_inletActiveCoolTargetT", "can_id": 0x312, "metric": "batteryCoolTarget", "refresh_key": "batteryCoolTarget", "dest": "TLP_DEST_BATTERY_COOL_TARGET"},
    {"tlp_name": "BMS_inletActiveHeatTargetT", "can_id": 0x312, "metric": "batteryHeatTarget", "refresh_key": "batteryHeatTarget", "dest": "TLP_DEST_BATTERY_HEAT_TARGET"},
    {"tlp_name": "BMS_maxRegenPower", "can_id": 0x252, "metric": "maxRegen", "refresh_key": "maxRegen", "dest": "TLP_DEST_MAX_REGEN"},
    {"tlp_name": "BMS_maxDischargePower", "can_id": 0x252, "metric": "maxDischarge", "refresh_key": "maxDischarge", "dest": "TLP_DEST_MAX_DISCHARGE"},
    {"tlp_name": "VCFRONT_tempCoolantBatInlet", "can_id": 0x321, "metric": "tempCoolandBatInlet", "refresh_key": "tempCoolandBatInlet", "dest": "TLP_DEST_TEMP_COOLANT_BAT_INLET"},
    {"tlp_name": "VCFRONT_tempCoolantPTInlet", "can_id": 0x321, "metric": "tempCoolandBatPTlet", "refresh_key": "tempCoolandBatPTlet", "dest": "TLP_DEST_TEMP_COOLANT_PT_INLET"},
    {"tlp_name": "BMS_nominalFullPackEnergy", "can_id": 0x352, "metric": "nominalFullPackEnergy", "refresh_key": "nominalFullPackEnergy", "dest": "TLP_DEST_NOMINAL_FULL_PACK_ENERGY"},
    {"tlp_name": "BMS_nominalEnergyRemaining", "can_id": 0x352, "metric": "nominalEnergyRemaining", "refresh_key": "nominalEnergyRemaining", "dest": "TLP_DEST_NOMINAL_ENERGY_REMAINING"},
    {"tlp_name": "BMS_energyBuffer", "can_id": 0x352, "metric": "energyBuffer", "refresh_key": "energyBuffer", "dest": "TLP_DEST_ENERGY_BUFFER"},
    {"tlp_name": "BMS_expectedEnergyRemaining", "can_id": 0x352, "metric": "expectedEnergyRemaining", "refresh_key": "expectedEnergyRemaining", "dest": "TLP_DEST_EXPECTED_ENERGY_REMAINING"},
    {"tlp_name": "DI_vehicleSpeed", "can_id": 0x257, "metric": "UIspeed", "refresh_key": "UIspeed", "dest": "TLP_DEST_UI_SPEED"},
    {"tlp_name": "DIF_elecPower", "can_id": 0x2E5, "metric": "frontPower", "refresh_key": "frontPower", "dest": "TLP_DEST_FRONT_POWER"},
    {"tlp_name": "DIF_drivePowerMax", "can_id": 0x2E5, "metric": "frontPowerLimit", "refresh_key": "frontPowerLimit", "dest": "TLP_DEST_FRONT_POWER_LIMIT"},
    {"tlp_name": "DIR_elecPower", "can_id": 0x266, "metric": "rearPower", "refresh_key": "rearPower", "dest": "TLP_DEST_REAR_POWER"},
    {"tlp_name": "DIR_drivePowerMax", "can_id": 0x266, "metric": "rearPowerLimit", "refresh_key": "rearPowerLimit", "dest": "TLP_DEST_REAR_POWER_LIMIT"},
    {"tlp_name": "VCRIGHT_hvacCabinTempEst", "can_id": 0x243, "metric": "cabin_temp", "refresh_key": "cabin_temp", "dest": "TLP_DEST_CABIN_TEMP"},
    {"tlp_name": "VCRIGHT_thsHumidity", "can_id": 0x383, "metric": "cabin_humidity", "refresh_key": "cabin_humidity", "dest": "TLP_DEST_CABIN_HUMIDITY"},
    {"tlp_name": "DIF_inverterT", "can_id": 0x376, "metric": "frontInverterTemp", "refresh_key": "frontInverterTemp", "dest": "TLP_DEST_FRONT_INVERTER_TEMP"},
    {"tlp_name": "DIR_inverterT", "can_id": 0x315, "metric": "rearInverterTemp", "refresh_key": "rearInverterTemp", "dest": "TLP_DEST_REAR_INVERTER_TEMP"},
    {"tlp_name": "DI_odometer", "can_id": 0x3B6, "metric": "odometer", "refresh_key": "odometer", "dest": "TLP_DEST_ODOMETER"},
    {"tlp_name": "VCFRONT_coolantFlowBatActual", "can_id": 0x241, "metric": "coolantFlowBatActual", "refresh_key": "coolantFlowBatActual", "dest": "TLP_DEST_COOLANT_FLOW_BAT"},
    {"tlp_name": "VCFRONT_coolantFlowPTActual", "can_id": 0x241, "metric": "coolantFlowPTActual", "refresh_key": "coolantFlowPTActual", "dest": "TLP_DEST_COOLANT_FLOW_PT"},
    {"tlp_name": "UI_displayOn", "can_id": 0x353, "metric": "displayOn", "refresh_key": "displayOn", "dest": "TLP_DEST_DISPLAY_ON"},
]

# Plan spot-checks against this 3/Y preset. Fail generation if the TLP drifts.
SPOT_CHECKS = {
    ("DIR_torqueActual", 0x1D8): {"start_bit": 21, "factor": 0.222, "signed": True},
    ("DIF_inverterT", 0x376): {"start_bit": 16, "muxed": True, "mux_min": 0, "mux_max": 0},
    ("BMS_maxDischargePower", 0x252): {"factor": 0.013},
    ("PCS_chgInputVoltage", 0x264): {"factor": 0.033},
    ("BMS_socUI", 0x292): {"start_bit": 10, "factor": 0.1},
}


class TlpError(RuntimeError):
    pass


def load_tlp(path: Path) -> dict[str, Any]:
    raw = path.read_bytes()
    try:
        payload = zlib.decompress(raw, -15)
    except zlib.error as exc:
        raise TlpError(f"Failed to raw-deflate decompress {path}: {exc}") from exc
    try:
        obj = json.loads(payload)
    except json.JSONDecodeError as exc:
        raise TlpError(f"Decompressed TLP is not JSON: {exc}") from exc
    if not isinstance(obj, dict) or "preset" not in obj:
        raise TlpError("TLP JSON is missing top-level 'preset'")
    preset = obj["preset"]
    if not isinstance(preset, dict) or "messages" not in preset:
        raise TlpError("TLP preset is missing messages[]")
    return obj


def nearly_equal(a: float, b: float, tol: float = 1e-9) -> bool:
    return math.isclose(float(a), float(b), rel_tol=0.0, abs_tol=tol)


def fmt_float(value: float) -> str:
    rounded = round(float(value), 12)
    text = f"{rounded:.12g}"
    if "e" not in text and "E" not in text and "." not in text:
        text += ".0"
    return text + "f"


def index_messages(messages: list[dict[str, Any]]) -> tuple[dict[tuple[str, int], tuple[dict, dict]], dict[str, tuple[dict, dict]]]:
    by_name_id: dict[tuple[str, int], tuple[dict, dict]] = {}
    by_uuid: dict[str, tuple[dict, dict]] = {}
    for message in messages:
        can_id = int(message["message_id"])
        for signal in message.get("signals") or []:
            key = (signal["name"], can_id)
            if key in by_name_id:
                raise TlpError(f"Duplicate TLP signal {signal['name']} on 0x{can_id:03X}")
            by_name_id[key] = (message, signal)
            by_uuid[signal["id"]] = (message, signal)
    return by_name_id, by_uuid


def mux_fields(message: dict[str, Any], signal: dict[str, Any], by_uuid: dict[str, tuple[dict, dict]]) -> dict[str, Any] | None:
    ranges = signal.get("multiplexer_ranges")
    mux_uuid = signal.get("multiplexer_signal_uuid")
    if not ranges and not mux_uuid:
        return None
    if not ranges or not mux_uuid:
        raise TlpError(f"{signal['name']} has incomplete mux metadata")
    if mux_uuid not in by_uuid:
        raise TlpError(f"{signal['name']} mux uuid {mux_uuid} not found")
    mux_message, mux_signal = by_uuid[mux_uuid]
    if mux_message["message_id"] != message["message_id"]:
        raise TlpError(f"{signal['name']} mux signal is on a different message")
    if mux_signal.get("type") != "Standard":
        raise TlpError(f"{signal['name']} mux selector {mux_signal.get('name')} is not Standard")
    mins = [int(pair[0]) for pair in ranges]
    maxs = [int(pair[1]) for pair in ranges]
    mux_min = min(mins)
    mux_max = max(maxs)
    mux_start = int(mux_signal["start_bit"])
    mux_length = int(mux_signal["signal_size"])
    if mux_min < 0 or mux_max > 255:
        raise TlpError(f"{signal['name']} mux range {mux_min}..{mux_max} does not fit uint8")
    if mux_length < 1 or mux_length > 16:
        raise TlpError(f"{signal['name']} mux selector length {mux_length} is outside 1..16")
    if mux_start < 0 or mux_start + mux_length > int(message["size"]) * 8:
        raise TlpError(f"{signal['name']} mux selector bits exceed DLC {message['size']}")
    return {
        "name": mux_signal["name"],
        "start_bit": mux_start,
        "bit_length": mux_length,
        "min": mux_min,
        "max": mux_max,
        "ranges": [[int(a), int(b)] for a, b in ranges],
    }


def extract_dashboard_signals(tlp: dict[str, Any]) -> tuple[list[dict[str, Any]], dict[str, Any]]:
    preset = tlp["preset"]
    messages = preset["messages"]
    by_name_id, by_uuid = index_messages(messages)
    extracted: list[dict[str, Any]] = []

    for spec in DASHBOARD_METRICS:
        name = spec["tlp_name"]
        can_id = int(spec["can_id"])
        key = (name, can_id)
        if key not in by_name_id:
            raise TlpError(f"TLP is missing Standard signal {name} on 0x{can_id:03X}")
        message, signal = by_name_id[key]
        if signal.get("type") != "Standard":
            raise TlpError(f"{name} is type {signal.get('type')}; Calculated/JS signals are skipped")
        if signal.get("script"):
            raise TlpError(f"{name} has a script; Calculated/JS signals are skipped")

        start_bit = int(signal["start_bit"])
        bit_length = int(signal["signal_size"])
        min_dlc = int(message["size"])
        if bit_length < 1 or bit_length > 32:
            raise TlpError(f"{name} bit length {bit_length} is outside 1..32")
        if start_bit < 0 or start_bit + bit_length > min_dlc * 8:
            raise TlpError(f"{name} bits {start_bit}|{bit_length} exceed DLC {min_dlc}")

        signed = signal.get("signed_type") == "Signed"
        little = signal.get("byte_order") == "LittleEndian"
        if signal.get("byte_order") not in ("LittleEndian", "BigEndian"):
            raise TlpError(f"{name} has unknown byte order {signal.get('byte_order')}")

        mux = mux_fields(message, signal, by_uuid)
        factor = float(signal["factor"])
        offset = float(signal["offset"])
        row = {
            "name": name,
            "can_id": can_id,
            "can_id_hex": f"0x{can_id:03X}",
            "message_name": message["name"],
            "min_dlc": min_dlc,
            "start_bit": start_bit,
            "bit_length": bit_length,
            "signed": signed,
            "little_endian": little,
            "byte_order": signal["byte_order"],
            "factor": factor,
            "offset": offset,
            "unit": signal.get("unit") or "",
            "minimum": signal.get("minimum"),
            "maximum": signal.get("maximum"),
            "mux": mux,
            "metric": spec["metric"],
            "refresh_key": spec["refresh_key"],
            "dest": spec["dest"],
        }
        extracted.append(row)

    names = [row["name"] for row in extracted]
    if "BMS_socAvg" in names:
        raise TlpError("Dashboard SOC must use BMS_socUI, not BMS_socAvg")
    if "BMS_socUI" not in names:
        raise TlpError("Dashboard SOC is missing BMS_socUI")
    if any(row["name"].startswith("JS_") for row in extracted):
        raise TlpError("Calculated JS_ signals must not be emitted")

    skipped_calculated = []
    for message in messages:
        for signal in message.get("signals") or []:
            if signal.get("type") != "Standard" or signal.get("script"):
                skipped_calculated.append(signal["name"])

    by_key = {(row["name"], row["can_id"]): row for row in extracted}
    for (name, can_id), expect in SPOT_CHECKS.items():
        row = by_key.get((name, can_id))
        if row is None:
            raise TlpError(f"Spot-check signal missing: {name} 0x{can_id:03X}")
        if "start_bit" in expect and row["start_bit"] != expect["start_bit"]:
            raise TlpError(f"{name} start_bit {row['start_bit']} != {expect['start_bit']}")
        if "factor" in expect and not nearly_equal(row["factor"], expect["factor"]):
            raise TlpError(f"{name} factor {row['factor']} != {expect['factor']}")
        if "signed" in expect and row["signed"] != expect["signed"]:
            raise TlpError(f"{name} signed {row['signed']} != {expect['signed']}")
        if expect.get("muxed") and not row["mux"]:
            raise TlpError(f"{name} should be muxed in the TLP")
        if "mux_min" in expect:
            if not row["mux"] or row["mux"]["min"] != expect["mux_min"] or row["mux"]["max"] != expect["mux_max"]:
                raise TlpError(f"{name} mux range mismatch: {row['mux']}")

    meta = {
        "source": DEFAULT_TLP.name,
        "tlp_version": tlp.get("tlpVersion"),
        "app_version": tlp.get("appVersion"),
        "preset_name": (preset.get("fields") or {}).get("name"),
        "preset_version": preset.get("version"),
        "preset_id": preset.get("id"),
        "derived": [
            {
                "metric": "battPower",
                "refreshKey": "battPower",
                "formula": "BMS_packVoltage * BMS_packCurrentFiltered",
                "note": "Firmware derives pack power. TLP JS_BattPower is a Calculated signal and is not emitted.",
            }
        ],
        "skipped_calculated": skipped_calculated,
    }
    return extracted, meta


def flags_for(row: dict[str, Any]) -> int:
    flags = 0
    if row["signed"]:
        flags |= TLP_FLAG_SIGNED
    if row["little_endian"]:
        flags |= TLP_FLAG_LITTLE_ENDIAN
    if row["mux"]:
        flags |= TLP_FLAG_HAS_MUX
    return flags


def c_string(value: str) -> str:
    return json.dumps(value, ensure_ascii=True)


def render_header(rows: list[dict[str, Any]]) -> str:
    dests = []
    seen = set()
    for row in rows:
        if row["dest"] not in seen:
            dests.append(row["dest"])
            seen.add(row["dest"])

    dest_lines = ["  TLP_DEST_NONE = 0,"]
    dest_lines.extend(f"  {name}," for name in dests)
    dest_lines.append("  TLP_DEST_COUNT")

    return f"""/* Generated by tools/gen_tlp_signals.py. Do not edit. */
#ifndef TLP_SIGNALS_GENERATED_H
#define TLP_SIGNALS_GENERATED_H

#include <stdint.h>

#if defined(ARDUINO)
#include <Arduino.h>
#endif

#ifndef PROGMEM
#define PROGMEM
#endif

#define TLP_FLAG_SIGNED         0x01
#define TLP_FLAG_LITTLE_ENDIAN  0x02
#define TLP_FLAG_HAS_MUX        0x04

typedef enum {{
{chr(10).join(dest_lines)}
}} TlpDest;

typedef struct {{
  uint16_t can_id;
  uint8_t min_dlc;
  uint8_t start_bit;
  uint8_t bit_length;
  uint8_t flags;
  uint8_t mux_start_bit;
  uint8_t mux_bit_length;
  uint8_t mux_min;
  uint8_t mux_max;
  uint8_t dest;
  float factor;
  float offset;
  const char *name;
  const char *unit;
}} TlpSignalDef;

#ifdef __cplusplus
extern "C" {{
#endif

extern const TlpSignalDef TLP_SIGNALS[] PROGMEM;
extern const uint16_t TLP_SIGNAL_COUNT;

#ifdef __cplusplus
}}
#endif

#endif /* TLP_SIGNALS_GENERATED_H */
"""


def render_source(rows: list[dict[str, Any]], meta: dict[str, Any]) -> str:
    lines = [
        "/* Generated by tools/gen_tlp_signals.py. Do not edit. */",
        f"/* Source: {meta['source']} preset {meta.get('preset_version')} */",
        "#if defined(ARDUINO)",
        "#include <Arduino.h>",
        "#endif",
        '#include "tlpSignals.generated.h"',
        "",
        "const TlpSignalDef TLP_SIGNALS[] PROGMEM = {",
    ]
    for row in rows:
        mux = row["mux"] or {"start_bit": 0, "bit_length": 0, "min": 0, "max": 0}
        comment = row["name"]
        if row["mux"]:
            comment += f" mux {row['mux']['name']}={row['mux']['min']}"
            if row["mux"]["max"] != row["mux"]["min"]:
                comment += f"..{row['mux']['max']}"
        lines.append(
            "  {"
            f"{row['can_id_hex']}, {row['min_dlc']}, {row['start_bit']}, {row['bit_length']}, "
            f"0x{flags_for(row):02X}, {mux['start_bit']}, {mux['bit_length']}, {mux['min']}, {mux['max']}, "
            f"{row['dest']}, {fmt_float(row['factor'])}, {fmt_float(row['offset'])}, "
            f"{c_string(row['name'])}, {c_string(row['unit'])}"
            f"}}, /* {comment} -> {row['metric']} */"
        )
    lines.extend(
        [
            "};",
            "",
            "const uint16_t TLP_SIGNAL_COUNT = (uint16_t)(sizeof(TLP_SIGNALS) / sizeof(TLP_SIGNALS[0]));",
            "",
        ]
    )
    return "\n".join(lines)


def catalog_payload(rows: list[dict[str, Any]], meta: dict[str, Any]) -> dict[str, Any]:
    signals = []
    for row in rows:
        item = {
            "name": row["name"],
            "canId": row["can_id"],
            "canIdHex": row["can_id_hex"],
            "message": row["message_name"],
            "minDlc": row["min_dlc"],
            "startBit": row["start_bit"],
            "bitLength": row["bit_length"],
            "signed": row["signed"],
            "byteOrder": row["byte_order"],
            "factor": round(row["factor"], 12),
            "offset": round(row["offset"], 12),
            "unit": row["unit"],
            "minimum": row["minimum"],
            "maximum": row["maximum"],
            "metric": row["metric"],
            "refreshKey": row["refresh_key"],
            "mux": None,
        }
        if row["mux"]:
            item["mux"] = {
                "name": row["mux"]["name"],
                "startBit": row["mux"]["start_bit"],
                "bitLength": row["mux"]["bit_length"],
                "min": row["mux"]["min"],
                "max": row["mux"]["max"],
                "ranges": row["mux"]["ranges"],
            }
        signals.append(item)
    return {
        "source": meta["source"],
        "presetName": meta.get("preset_name"),
        "presetVersion": meta.get("preset_version"),
        "signals": signals,
        "derived": meta["derived"],
        "skippedCalculated": meta["skipped_calculated"],
    }


def render_json(catalog: dict[str, Any]) -> str:
    return json.dumps(catalog, indent=2, ensure_ascii=True) + "\n"


def render_js(catalog: dict[str, Any]) -> str:
    body = json.dumps(catalog, indent=2, ensure_ascii=True)
    return (
        "/* Generated by tools/gen_tlp_signals.py. Do not edit. */\n"
        "(function (root) {\n"
        "  var catalog = "
        + body.replace("\n", "\n  ")
        + ";\n"
        "  root.TLP_SIGNAL_CATALOG = catalog;\n"
        "  root.TLP_SIGNALS = catalog.signals;\n"
        "})(typeof window !== 'undefined' ? window : this);\n"
    )


def write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tlp", type=Path, default=DEFAULT_TLP, help="Path to the tesLAX .tlp preset")
    parser.add_argument("--header", type=Path, default=DEFAULT_HEADER)
    parser.add_argument("--source", type=Path, default=DEFAULT_SOURCE)
    parser.add_argument("--json", type=Path, default=DEFAULT_JSON)
    parser.add_argument("--js", type=Path, default=DEFAULT_JS)
    parser.add_argument("--stdout-catalog", action="store_true", help="Print the JSON catalog after writing files")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv if argv is not None else sys.argv[1:])
    tlp_path = args.tlp if args.tlp.is_absolute() else (Path.cwd() / args.tlp)
    if not tlp_path.is_file():
        print(f"TLP not found: {tlp_path}", file=sys.stderr)
        return 1
    try:
        tlp = load_tlp(tlp_path)
        rows, meta = extract_dashboard_signals(tlp)
    except TlpError as exc:
        print(f"gen_tlp_signals: {exc}", file=sys.stderr)
        return 1

    meta["source"] = tlp_path.name
    catalog = catalog_payload(rows, meta)
    write_text(args.header, render_header(rows))
    write_text(args.source, render_source(rows, meta))
    write_text(args.json, render_json(catalog))
    write_text(args.js, render_js(catalog))

    print(f"Wrote {len(rows)} dashboard signals from {tlp_path.name}")
    print(f"  {args.header}")
    print(f"  {args.source}")
    print(f"  {args.json}")
    print(f"  {args.js}")
    if args.stdout_catalog:
        print(render_json(catalog), end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())
