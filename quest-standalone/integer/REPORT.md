# Option B · Integer arithmetic, shifts and flags

**The isolated build accepts 145,441 of 162,766 complete blocks (89.4%)** in the prepared European inventory, up from 121,602 (74.7%). The Quest 3 ran five fixed synthetic programs. A full game boot, a PC-free installation and gameplay performance remain untested.

## Coverage

| Measure | Previous build | Integer build |
|---|---:|---:|
| Accepted instruction sites | 877,304 | 907,078 (98.1%) |
| Accepted complete blocks | 121,602 | 145,441 (89.4%) |
| Rejected complete blocks | 41,164 | 17,325 |

[All 29,774 sites previously classified as missing integer operations](coverage.json) now translate. Of those, 15,168 are integer, shift, flag or register operations, 14,116 are no-ops and 490 are terminal guest PC writes. This includes 352 MOV and 138 ADD destinations of PC. These update the next guest address in w15. They cannot jump directly to a host address. Wait instructions and unsupported control transfers remain rejected. The figures describe static coverage, not the percentage of a working port.

## Implementation

The OPTIONB_INTEGER build adds [integer lowering](lower.h) and [multiply and media instructions](media.inc) to the isolated translator. It emits ARM64 for register and immediate shifts including RRX, TST and TEQ, carry arithmetic, extensions and rotations, signed halfword and 64-bit products, packing, counting leading zeros, byte reversal and saturation. Logical operations preserve overflow and use the outgoing shift bit for carry. Multiplication with flags preserves both carry and overflow. Saturation sets a sticky Q bit.

This build uses the saved scratch registers x19, x23 and x24 of the [existing memory bridge](../memory/bridge.S). Callers must provide a 52-word bank. Word 51 stores the guest Q bit in bit 27 separately from the NZCV word. Keep this field with each guest thread across block calls. Reserve 24 words per guest operation plus two initial words. The lab does not integrate that state with gameplay, saves or thread switching.

## Verification

* [Inventory scan](scan_integer.py) compared Windows and emulated ARM64 translator output for all 162,766 blocks, checking bytes or rejection. Previously accepted blocks retained their bytes.
* [Differential execution](differential.json) passed **42,944 comparisons** against the pinned title ALU and Unicorn ARM32. The tests cover 1,599 distinct forms normalised to an unconditional predicate, each under all 16 NZCV combinations. Separate cases cover all 15 supported conditions, input aliases, signed limits and every low-byte shift count with both incoming carry values for MOVS, ADCS and SBCS. Another 15 negative cases were rejected. For skipped instructions, the harness checks unchanged state and the sequential PC because the title helper assumes a true condition. Guest PC tests use aligned values and stop without following them.
* [First Quest run](quest.txt) and [restart](restart.txt) each passed the same **20,480 cases**. Each run covered 16 NZCV states and 16 selected shift counts, with 2,364 newly set saturation flags. The [probe](probe.cpp) checked all 564 bytes against [independent assembly](oracle.S) before executing the [five programs](examples.s). Its reference comes from the unmodified title ALU. The reference bus write generation stayed unchanged.
* The separate app org.ocarinaquest.lab.alu requested no permissions. Its installed APK hash was verified before removal and its absence confirmed afterwards. The six SHA-256 entries in [before](before.txt) and [after](after.txt) match for the installed game, both local game APKs and the Windows installer, helper and archive.

## Remaining work

The [gap analysis](gaps.json) leaves 17,457 unsupported instruction sites. The largest groups are 10,240 multiple-register transfers involving PC, 5,717 other control-flow exits and 890 single transfers involving PC. The rest comprise 326 service sites and 284 system sites. The next step is a checked dispatcher for guest returns and indirect control flow. It needs to validate targets and instruction state, propagate precise faults, respect runtime callbacks and enforce execution budgets. PC-writing loads must preserve memory ordering through that dispatcher. Full integration, game preparation on the headset and performance testing remain separate milestones.

## Reproduce privately

Use the earlier local lab builds, private block index and prepared input. In this directory run build.cmd on Windows and bash fixtures.sh and bash assemble.sh in WSL. Run the following on Windows with assertions enabled.

```powershell
python -B inventory_alu.py
python -B scan_integer.py
python -B gaps.py
python -B check.py
python -B compare.py
```

The optional WSL build.sh creates integer-test.apk with a disposable test key. Verify the package is absent before installation. The instrumentation target is org.ocarinaquest.lab.alu/.Check. Verify the installed hash before removing only that package. No production deployment is part of these tests.
