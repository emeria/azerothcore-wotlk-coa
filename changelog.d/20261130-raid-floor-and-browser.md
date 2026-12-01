---
area: server
type: changed
audience: players
title: Raids have a lowest level, and the raid browser no longer locks raids below your level
---
A raid's door now refuses a character below the raid's lowest level (56 for Zul'Gurub, 60 for the other Classic raids), where before any level could walk in. A character above a raid's level range can now list for it in the raid browser; before, it showed as locked. `Raids.EnforceLowestLevel = 0` and `Raids.NoUpperLevel = 0` turn either change off.
