# Saving Child project instructions

- Read [Knowledge Graph.md](Knowledge%20Graph.md) and `Config/DefaultGame.ini` before changing this project.
- For each completed batch of project changes, bump `ProjectVersion` in `Config/DefaultGame.ini` and add a matching entry to the version history in `Knowledge Graph.md`. Use the patch number for fixes and maintenance, the minor number for new features, and the major number for intentional breaking releases.
- Update the graph and file mappings whenever feature relationships, responsibilities, or entry points change. Record which checks ran and which gameplay checks are still open. Keep historical entries intact.
- Leave in-game testing to the user. Do not control their PC unless they explicitly ask.
- Keep pursuit tied to sight or the last sighting until confirmed arrival. The default director and trick settings must never take control during pursuit. Preserve the established sight, speed, turn rate, decision tick, capture and search-blend values unless the user requests a change.
- Use continuous local steering during pursuit. Reserve chase navigation requests for a floor change or sustained blockage by a large obstacle, and keep door clearance and thrown-item bounce separate from movement collision. Keep chase fixes independent of the placeholder map and placement scripts.
