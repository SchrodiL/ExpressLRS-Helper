/*
 * Geometry for the on-screen five-way joystick.
 *
 * Kept free of DOM and wasm so the mapping can be tested in Node: the pointer
 * position decides one of five contacts, and the knob travel is what the CSS
 * animates. The real switch has no diagonal contact either - the resistor
 * ladder reports exactly one of five voltages - so a diagonal drag picks the
 * dominant axis rather than inventing a sixth state.
 */

export const JOYSTICK_KEYS = ['up', 'down', 'left', 'right', 'center'];

/* How far the knob follows the pointer, in CSS pixels. */
export const KNOB_TRAVEL = 20;

/* Radius of the untouched contact area, in CSS pixels. Matches the size of the
 * centre button, so a press that looks like it lands on "select" is one. */
export const JOYSTICK_DEAD_ZONE = 16;

/*
 * Map a pointer offset from the knob centre (screen coordinates, +y down) to a
 * key. Inside the dead zone the stick is being pressed, not tilted.
 */
export function joystickKey(dx, dy, deadZone = JOYSTICK_DEAD_ZONE) {
  if (!Number.isFinite(dx) || !Number.isFinite(dy)) return 'center';
  const distance = Math.hypot(dx, dy);
  if (distance <= deadZone) return 'center';
  if (Math.abs(dx) >= Math.abs(dy)) return dx > 0 ? 'right' : 'left';
  return dy > 0 ? 'down' : 'up';
}

/*
 * Knob displacement for a key. The knob only moves along one axis, like the
 * real stick, and returns to the middle for a centre press.
 */
export function knobOffset(key) {
  switch (key) {
    case 'up': return { x: 0, y: -KNOB_TRAVEL };
    case 'down': return { x: 0, y: KNOB_TRAVEL };
    case 'left': return { x: -KNOB_TRAVEL, y: 0 };
    case 'right': return { x: KNOB_TRAVEL, y: 0 };
    default: return { x: 0, y: 0 };
  }
}
