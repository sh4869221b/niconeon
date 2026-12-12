# First-sync handoff experiment

This is a Windows QA kit. Its inherited README describes the earlier full sweep. Use this shorter test instead.
Verify the kit archive and the original unmodified, zipped Actions runtime 16598159981 before extracting the kit.
From the kit directory in PowerShell 7, run

```powershell
./run.ps1 -RuntimeArchive 'C:\qa\runtime-16598159981.zip'
python -B ./qualify.py (Get-ChildItem -Directory results-* | Sort-Object CreationTime -Descending | Select-Object -First 1).FullName
```

The first command uses local synthetic media and private scratch directories only. Never start the stock executable.
The second checks the native Intel OpenGL adapter. Hosted CI supplies -Hosted and --hosted for llvmpipe.
Keep only the result folder for analysis. Exit 2 indicates invalid evidence, 3 indicates a missed or
unexercised condition. A test failure does not authorize changing the QPA, thresholds, or fixture.

The real Qt Quick render-control fixture pins the two timeline reconstructions to 1266 and 25033 ms.
It freezes motion and manually drives three render opportunities while independently repainting the
background. It never waits inside the scene graph. Driver barriers before paint, after publish and
before queued item delivery establish ordering, not elapsed time. Check the actual GL IDs and full
frame hashes against the GUI path. The lead control completes beforehand by construction. The
after-ack and after-pull controls must miss first in both arms. With no intervention, both must
also miss the next draw when queued delivery is withheld. Direct notification is a separate control.

The natural movement tests have no injected barriers. Both arms use the one-shot GUI
handoff above, keeping image receipt on the render side. The same worker executable runs
two late-fetch pairs (timing then pixels, reversing order). Prior uses the service sample for
its opening keys. One carries up to eight distinct eligible texts with their first timestamps,
scanning up to 16 rows. Only keys strictly earlier than the actual restoration target are
offered. No new timer or service call is used. Out-of-range selections and stale metadata
decline speculation. The real earlier 27 claims vs 24 receipts failure is preserved in
drift.json. The drift unit tests check 900 to 1233 ms and require seven vs four actual paints.
A natural run may not cross this boundary. Inspect live_adjustments before drawing conclusions.
The first handoff-only experiment with the other four pairs is separately archived in kit 16612663955.
A pulse alone cannot
prove an earlier draw. Record misses, unexercised branches and final appearance independently.
The fixed.json file is the audit of prior hosted raw traces. It includes the seven misses and the
older GUI comparison. Relative times in milliseconds use admission as zero in each process. The
source, pose timing and scheduler vary between processes. No inference about physical scanout.
Prior forced cold failure and separate offscreen font mismatch remain open regardless of this result.

The fixed test checks that both measured draws follow the empty initialization,
carry the admitted IDs in their synchronized poses and preserve the same order.
In the playback reports, held counts a distinct publication observed in the GUI
callback. Unopposed means that no competing notified update was observed and
the next sync received a sprite with its first visible GL submission in that
sync. Qt can schedule other work, so this is an attribution bound. Only the
controlled event ordering tests the counterfactual. An absent branch remains
unexercised even if every visible image is correct.
