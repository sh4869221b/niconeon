# Windows QA only · equal-ready raster replay

From an extracted kit, use 64-bit Python 3.11+ on Windows.
`python -B replay.py C:\qa\16504855750.zip C:\qa\fresh-results`
Only the text column changes versus the original unique 200/s fixture.
In 1-based order, IDs 2+3, 4+5 through 5998+5999 share each pair's first text.
The 6000 original IDs and timings remain intact, with 3001 unique rasters.
The ordinal is a per-comment expansion of the single sprite receipt.
Use the unmodified GitHub Actions archive. Only the two replay probes run.
Synthetic sm90001, 30 seconds, 200 distinct IDs per second, 1264×661 DPR 1,
single-threaded motion, 17 ms simulated sync, 50 ms ingress, no adaptive QoS.
The harness holds simulated time until the result is ready with a 3 s assertion.
This barrier is absent from the actual application. Timings are elapsed milliseconds
for each function or batch and include preemption. Scheduling includes GUI bakes
in the baseline. It excludes the artificial barrier and explicit GUI adoption
in the candidate. Do not infer live deadlines, GPU display, or throughput.
CSV, atlas draws, ordered snapshots, nine CPU composites and backing checks must match.
The separate unit suite includes deliberate late work and the real-time app uses no barrier.
