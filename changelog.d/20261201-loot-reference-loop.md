---
area: server
type: fixed
audience: admins
title: Loot that refers back to itself no longer crashes the server at startup
---
If a loot row's Reference leads back to its own entry, the world server used to crash while loading with an empty crash dump. It now starts, logs the loop once in the error log, and treats that loot as having no quest items.
