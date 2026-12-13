# Agent rules: lark_bridge

Global rules: `C:\Users\user1\Desktop\Projects\ai_agent_guides\AGENTS.md`. This file adds repo rules.

## Before you say done
- Commit and push the source of every firmware image and APK you flashed or installed; say which commit each device now runs.
- The shared rig, the boards (S31, 32UE) and the 9 Pro use a lock file, `C:\Users\user1\AppData\Local\Temp\lbclk\RIG_LOCK`. Use `firmware\tools\rig-lock.ps1` (`check`, `take -Owner <name>`, `release -Owner <name>`); if held and under 2 h old, wait, and always release when done.
- Leave no test servers or background scripts running on the phones or the rig.
- The report lists every device you touched (phones, boards, rig) and the state each was left in: firmware/APK version, music state, home screen.
