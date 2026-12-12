# Worker 727 Windows adaptive playback diagnostic

Use Windows Intel OpenGL, Python 3.11+, DPR 1, a fresh folder per process, and the original
GitHub Actions runtime archive 16504855750 plus the original synthetic silent motion_sm9.mp4
(08146bc284b6aaf0d6975ce6b38e47e38e991dce09895a3a521953e5c2cbdc16).
No interactive inputs during capture. Do not run either exe directly.
Run sequentially, reversing order for the second pair. Example in PowerShell:

```
python -B run.py --candidate-archive C:\qa\16504855750.zip --video C:\qa\motion_sm9.mp4 --rate 400 --raster gui --output C:\qa\a1
python -B run.py --candidate-archive C:\qa\16504855750.zip --video C:\qa\motion_sm9.mp4 --rate 400 --raster worker --output C:\qa\b1
python -B analyze.py C:\qa\a1 C:\qa\b1
```

Repeat with rates 40, 100, 200 and new directories. Synthetic 30 s, 48 s wall, high
initial profile, real adaptive QoS, render pages8, motion worker on, null audio,
1264×661 overlay. No result barrier. Collection success does not imply strict_all_ids.
Compare equal_admitted, equal_admission_order and equal_submitted before interpreting timing.
The launcher's temporary DB/INI check, renderer and duplicate/overflow gates remain required.
The original ids[6] column now means first GUI-ready time in both arms.
paints per input contains first bake start, last successful completion, last GUI adoption
(ns relative to process probe) and number of completed bakes. Last GUI time can precede
a cancelled retry, excluded from the matched interval. Last snapshot is not an ink deadline.
schedule includes inline GUI bakes or worker dispatch, and can include claim.
Queue and publishToClaim are per batch. guiClaim includes downstream re-evaluation.
Elapsed times include preemption. GL submission and Qt swaps do not prove scanout.
