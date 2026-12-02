# Launcher text rendering ANR (2026-12-02)

The supplied ANR reports a 5-second focus-event timeout in MainActivity, about
8.9 seconds of main-thread CPU during an 11-second process lifetime, and a
runnable main thread inside Compose TextStringSimpleNode / Android Layout text
drawing. It does not show a GPU fence wait or a native frame-generation call.
Memory pressure averages are near zero; the high RSS peak alone does not prove
an out-of-memory failure. The report is a sampled stack and does not identify
the text string or establish that this stack occupied the entire timeout.

The source contains a matching unbounded-work path: session logs (up to 2 MB)
and crash reports are handed to a single Text inside verticalScroll. A viewport
height limit does not bound that Text's full paragraph layout and drawing cost.
The launcher also automatically opens pending crash reports on resume, which
can repeat problematic text drawing after restarting. This is a credible cause;
the exact dialog at the time of this ANR has not been independently confirmed.

DiagnosticText now splits text on a background dispatcher into bounded chunks,
then uses a height-limited lazy list. Each text layout contains at most 512 UTF-16
code units; newline-free log records cannot bypass the limit. Chunk preparation
is linear in input size and preserves surrogate pairs and the original text.
The crash dialog and both session-log viewers use it, as does the path-log dialog.
Copy/export keep the complete original report. The virtual-app viewer's stop/read
operation also runs off the main thread.

Regression coverage includes a 2 MB newline-free input, blank lines/CRLF/Unicode,
and an instrumented test that renders a 2 MB report, scrolls to its end, and closes
the real crash dialog. Rendering is bounded by the viewport rather than log size.
This change does not disable or change frame generation or its diagnostics.

Validation: `assembleDebug testDebugUnitTest assembleDebugAndroidTest
-x spotlessApply` succeeded. All three chunking unit tests passed. After installing
both APKs on the connected OnePlus PJD110, `DiagnosticTextUiTest` passed: the
2 MB report rendered, scrolled to its end, and dismissed. Android's runner
reported 1.729 seconds for the test. These results validate the formerly
unbounded viewer path; they do not independently establish which Text was
responsible for the historical ANR.
