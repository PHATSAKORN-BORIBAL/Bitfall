# Security policy

Bitfall is an offline simulator. It opens no network connections, reads no
environment secrets and writes only the files named with `--json` or `--csv`.
The web page runs entirely in the browser and sends nothing; its only external
request is an optional Google Fonts stylesheet.

**Safety scope.** The flight software and the protection mechanisms are
demonstrations. They are not qualified for any real vehicle, medical device or
safety function.

**What was reviewed**

| Area | Measure |
|---|---|
| Command-line input | strict numeric parsing with ranges, unknown options rejected; tested in `tests/test_tools.py` |
| Simulator memory safety | every simulated address is range-checked before it indexes an array; AddressSanitizer, UBSan and ThreadSanitizer runs in `make sanitize` |
| Injected faults | any bit pattern in any latch must stay defined behaviour; fuzzed under sanitizers |
| Web page | no `eval`, no HTML built from data, WebAssembly module without imports |
| Supply chain | no third-party runtime dependencies |

**Reporting.** Please open a private security advisory on the GitHub repository
instead of a public issue.
