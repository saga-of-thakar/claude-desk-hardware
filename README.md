# Desk hardware for Claude Code

Two small ESP32 builds that move an AI agent's status off the screen and onto the desk.

| Build | What it does | Status |
|---|---|---|
| [Desk light](desk-light) | A light shows if Claude is working, needs me, or is done | Running on a real board |
| [Approve console](approve-console) | A screen and two buttons to allow or deny what Claude asks to do | Tested in software, not yet on the boards |

## Why

Agents work for minutes, then stop and wait for a person. If you don't notice, the time is lost. If you approve without reading, the control is lost. The light deals with the first problem. The console is my attempt at the second: approval should be quick, but never automatic.

## Limits

- The approve console has not run on real boards yet.
- The desk light accepts status messages from anyone on the same Wi-Fi. They can only change the light.

## What I learned

- **Test on the real thing.** Every bug in the desk light showed up only with a finger on the pin.
- **Fail towards the human.** If anything breaks, the console does nothing and the normal prompt appears.
- **Don't let a small screen hide a big command.** If it doesn't fit, it can't be approved there.

I am an operator, not a career developer. Claude Code wrote the firmware, the hooks and the tests. I chose what to build, set the safety rules and tested the light on the desk.

MIT licence.
