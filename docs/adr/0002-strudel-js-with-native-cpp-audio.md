# Keep Strudel JS with native C++ audio

Status: Accepted.

Reuse Strudel JS for language and patterns, and the original editor in a local WebView. Generate all music audio in C++. Keep evaluation and playback independent of the editor lifecycle and outside the real-time audio callback.

This preserves the familiar workflow while supporting native audio and background playback. Rewriting the language or editor in C++ is not required. Web Audio is not a fallback for missing native features.

QuickJS-NG and AAudio are the current implementation choices; their use alone does not prove full compatibility. The [PRD](../PRD.md) owns the product/runtime constraints, and [build status and verification](../BUILD-STATUS.md) records current evidence and limitations. Add runtime machinery only for a demonstrated compatibility or playback need.
