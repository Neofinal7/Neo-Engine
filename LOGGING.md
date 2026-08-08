# Neo Engine logging

Neo Engine has one logging API for the launcher, editor, project host, renderer,
asset pipeline, physics, jobs, and shader compilation. Each process writes a
timestamped log file to `<executable directory>/Logs` and also sends entries to
the debugger. The logger falls back to `%LOCALAPPDATA%/NeoEngine/Logs` if the
executable directory cannot be written.

## Adding logs to future code

Include `neo/core/Log.h`, then use the macros below. Categories are free-form;
use the subsystem name that will help filter a future debugging session.

```cpp
NEO_LOG_TRACE("Renderer", "Detailed per-frame information.");
NEO_LOG_DEBUG("Assets", "Useful development diagnostics.");
NEO_LOG_INFO("Engine", "A normal lifecycle event.");
NEO_LOG_WARNING("Physics", "A recoverable problem.");
NEO_LOG_ERROR("Project", "An operation failed.");
NEO_LOG_CRITICAL("Engine", "The process cannot safely continue.");

NEO_LOG_INFOF("Shader", "Compiled %s entry=%s target=%s.", path, entry, target);
```

Use `NEO_LOG_TRACE` for high-frequency diagnostics so normal logs stay useful.
The macros capture the source file and line automatically. The logger is safe
to call before explicit startup initialization, so newly added code can report
early failures too.

## Log level

The default minimum level is `INFO`. Set `NEO_LOG_LEVEL` to `trace`, `debug`,
`info`, `warning`, `error`, `critical`, or `off` before launching the engine.
Shader compilation through the shared DXC path logs the source path, entry
point, target profile, compiler diagnostics, and reflection failures, so future
shader files that use that path are covered automatically.
