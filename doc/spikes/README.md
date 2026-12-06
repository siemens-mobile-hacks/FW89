# Spikes

Results of time-boxed investigations that decide how to build something. One file per spike, named
after its task: `S0.1-nuttx.md`, `S0.3-dsp-toolchain.md`, …

Each file ends with a **recommendation** and the **evidence** for it: commands run, numbers
measured, what worked and what didn't. The coordinator turns an accepted recommendation into an
entry in [../decisions.md](../decisions.md).

Throwaway spike code stays on the spike's branch (`fw89-<name>`), which is kept after merging so
later tasks can read it. Only code a later task will reuse is merged, and then it must meet the
usual rules (MIT, layering, tests).
