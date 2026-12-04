# Saving Child project instructions

- Read [Knowledge Graph.md](Knowledge%20Graph.md) and `Config/DefaultGame.ini` before changing this project.
- For each completed batch of project changes, bump `ProjectVersion` in `Config/DefaultGame.ini` and add a matching entry to the version history in `Knowledge Graph.md`. Use the patch number for fixes and maintenance, the minor number for new features, and the major number for intentional breaking releases.
- Update the graph and file mappings whenever feature relationships, responsibilities, or entry points change. Record which checks ran and which gameplay checks are still open. Keep historical entries intact.
- Leave in-game testing to the user. Do not control their PC unless they explicitly ask.
