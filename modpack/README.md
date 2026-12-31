# arrowmods mod pack

Extra arrows for Logic Arrows, made with arrowmods.
**Needs arrowmods 2.7 or newer.** The green arrows are not in here, they come with arrowmods.

| Mod | Arrows |
| --- | --- |
| `lock` | **Lock**: while powered, freezes the arrow in front. It keeps its signal (a lit one keeps sending) and other mods can't move, turn or change it. |
| `notgates` | **NAND** and **XNOR** gates. |
| `spreader` | **Spreader**: touching spreaders light up together on the same tick, up to 16 steps away. |
| `copier` | **Copier**: copies the arrow behind it into the empty cell in front. |
| `mover` | **Mover**: moves forward while it is not powered, until something is in the way. |

Install: copy the folders you want into the `mods` folder next to `Logic Arrows.exe` and restart the
game. They show up on the toolbar's mod pages. To remove one, delete its folder.

Lock, in detail:

- The lock starts one tick after the Lock arrow lights and ends one tick after it goes out, like a signal.
- A Lock beats a Blocker: a locked arrow keeps its signal even while blocked. Block the Lock itself to release it.
- You can still edit a locked arrow yourself.
- An arrow that sends into its own Lock keeps it powered, so it stays locked.
- Two Locks facing each other: a frozen Lock keeps the power it had.
