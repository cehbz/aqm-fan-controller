---
name: check-board
description: >
  Run when the user asks to check, verify, validate, review, or audit the board,
  schematic, PCB, design, layout, BOM, netlist, sync, or connectivity.
  Also run when the user says "check again", "re-check", or "look for issues".
---

Run the following kicad-tools commands and analyze the results. Report issues, warnings, and a summary.

## 1. BOM extraction

```bash
kct bom $PROJECT_SCH
```

Check for missing/placeholder values, inconsistent footprints, missing LCSC part numbers.

## 2. Schematic summary

```bash
kct sch summary $PROJECT_SCH
```

## 3. PCB summary

```bash
kct pcb summary $PROJECT_PCB
```

Check footprint count matches schematic.

## 4. Schematic/PCB sync

```bash
kct validate --sync $PROJECT_SCH $PROJECT_PCB
```

## 5. ERC

```bash
kct erc $PROJECT_SCH
```

### Gotchas
- EasyEDA-imported symbols can have "Unspecified" pin types, causing spurious warnings.
- A `power_output` is required for every net with `power_input` pins. GND may need a `PWR_FLAG`.

## 6. DRC

```bash
kct check $PROJECT_PCB
```

### Gotchas
- kct's DRC does not account for net membership. Clearance violations may be false positives. Cross-reference against KiCad's built-in DRC.

## 7. Net connectivity

```bash
kct net-status $PROJECT_PCB
```

### Gotchas
- net-status ignores zones. Check "needs via to plane" has a matching filled zone.

```bash
kct zones list $PROJECT_PCB
```

Report in two categories:
- **Failures**: pads with no trace, via, or zone connection
- **Uncertain**: flag for manual verification

## 8. Additional checks

```bash
kct netlist list $PROJECT_SCH
kct placement check $PROJECT_PCB
kct detect-mistakes $PROJECT_PCB
```

### Gotchas
- A power net showing as `signal` in `netlist list` needs a PWR_FLAG or correct the symbol.

## Output format

Summary table of pass/fail/warn per check, then details for issues only.

## Variable resolution

Use most recent of save and autosave files:
- `$PROJECT_SCH`: !`ls -t *.kicad_sch 2>/dev/null | head -1`
- `$PROJECT_PCB`: !`ls -t *.kicad_pcb 2>/dev/null | head -1`
