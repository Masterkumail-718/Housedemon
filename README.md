# Saving Child

First-person horror gameplay prototype in **Unreal Engine 5.4**. The final title is **House Demon**.

See the [Knowledge Graph](Knowledge%20Graph.md) for feature relationships, version history, and verification status.

Open `SavingChild.uproject` in Unreal Engine 5.4.4. The saved `PrototypeHouse` level opens automatically. Press **Play** to start on the front porch. If prompted to rebuild the module, use the installed 5.4 toolchain.

| Input | Action |
| --- | --- |
| WASD | Walk |
| Mouse | Look |
| Shift | Sprint |
| C | Toggle crouch |
| E | Open or close the door under the crosshair, or pick up the item in view |
| 1–5 | Select an inventory slot and hold its item |
| Q | Toss the selected item in the direction you're looking |
| F | Toggle the flashlight |
| P | Open or close the pause menu |
| Esc | Open or close the pause menu in standalone play, or stop Play in Editor |

Open **Pause → Settings** to view the controls and change sprint mode. **Hold** sprints while Shift is down. **Toggle** starts and stops sprinting with successive presses. The choice is saved locally.

Start on the front porch. Aim at the front door and press **E** to enter. The house contains six original pickups and four water bottles for testing the five inventory slots. Pickups stay in the world when the inventory is full. Restart Play to reset the prototype.

The finished map is saved to `Content/Maps/PrototypeHouse.umap`. The native gameplay actors live in `Source/SavingChild`. The editor setup script and prepared mesh file are included so the map can be created from a fresh copy without downloading the Sketchfab archive again.

## Model credit

[House fully furnished](https://sketchfab.com/3d-models/house-fully-furnished-5b181524700140999d805603f7843373) by [Pasha](https://sketchfab.com/perga8-hAwguf-hybwup), under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Changes include rescaling, mesh cleanup, and separating movable door panels. See `SourceAssets/House-License.txt`.

[Water Bottle](https://sketchfab.com/3d-models/water-bottle-ca39d6f0333348e59e66cbe4258a028a) by [oscarherry3d](https://sketchfab.com/oscarherry3d), under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). The cap and bottle meshes were combined, centered, and rescaled for use as a pickup.

