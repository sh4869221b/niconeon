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

The natural movement tests have no injected barriers. Only the existing queued notification is
supplemented by a once-per-publication GUI update when an active image is held. The renderer retains
ownership of receipt. No extra clock, buffering, display pause, GUI painting, or forecast is added.
The same worker executable runs four targeted input pairs, alternating order. A pulse alone cannot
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
