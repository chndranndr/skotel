# Preserve Strudel music compatibility

Status: Accepted.

Preserve the pinned Strudel language, editor workflow, and all internal music features so users can migrate without learning a different language or changing in-scope API names. Minor sound-character differences are acceptable; unavailable features or different musical behavior fail compatibility.

MIDI, OSC, and Hydra remain deferred. Do not remove internal music features to simplify the C++ backend.

The [PRD](../PRD.md) defines the reference snapshot, full scope, and acceptance criteria. This decision adds no separate test quota or benchmark gate.
