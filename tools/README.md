# CANserver tools

## TLP decode codegen

`gen_tlp_signals.py` decompresses the tesLAX 3/Y preset (`3  Y EVs 2017+.tlp`) and writes compact dashboard decode tables plus a UI signal catalog.

The `.tlp` is raw-deflate JSON (`zlib` wbits `-15`) with `preset.messages[]` / `signals[]`. It is not a DBC. The generator extracts Standard signals only and skips Calculated/JS signals such as `JS_BattPower`. Pack power stays a firmware derived value (`BMS_packVoltage * BMS_packCurrentFiltered`).

From the repo root:

```bash
python3 tools/gen_tlp_signals.py
```

Optional paths:

```bash
python3 tools/gen_tlp_signals.py --tlp "3  Y EVs 2017+.tlp"
```

Outputs:

- `CANserver-master/CANserver-master/CANserver/tlpSignals.generated.h`
- `CANserver-master/CANserver-master/CANserver/tlpSignals.generated.cpp`
- `CANserver-master/CANserver-master/CANserver/data/tlpSignals.generated.json`
- `CANserver-master/CANserver-master/CANserver/data/tlpSignals.generated.js`

Re-run the generator whenever the `.tlp` is updated. Firmware decode still uses the existing hardcoded path until the table-driven decode change lands. `flash.sh` does not invoke this script yet.
