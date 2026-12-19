// Example JavaScript mod: a "Counter" on the unused arrow slot 41.
// It counts the ticks it is powered (kept in the arrow's own `extra` value, so it is saved with
// the map) and sends one pulse forward on every 4th one.

arrows.define({
  type: arrows.types.FREE_2,       // 41: unused by the game, already has a green sprite
  name: "Counter",
  sprite: "counter.png",

  tick(a) {
    if (!a.powered) return;
    const count = (a.extra + 1) % 4;
    arrows.extra(a.x, a.y, count);          // edits are applied after all arrows had their turn
    if (count === 0) {
      const [fx, fy] = a.front();
      arrows.send(fx, fy);
    }
  },
});

console.log("counter ready");
