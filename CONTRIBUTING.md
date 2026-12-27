# Contributing

1. `make all test` must pass. `make sanitize` and `make mutants` are slower and
   worth running before larger changes.
2. A change to `core/`, `firmware/` or `tools/harden.py` changes measured
   numbers. Re-run `make campaign` and commit the new files in `results/`
   together with `dist/index.html`; never edit a result by hand.
3. A new shortcut in the campaign engine needs a test that compares it with the
   naive engine on the same faults.
4. `core/` stays free of libc, allocation and pointers inside `Machine`.
5. A new instruction rule in `tools/harden.py` needs a unit test. Unknown
   instructions must stay a hard error.
6. If you plant a new kind of bug by accident, add it to
   `tools/mutation_test.py`.

Code style: C++20, two-space indent, comments that explain *why*. The build uses
`-Wall -Wextra -Wshadow -Wconversion -Werror`.
