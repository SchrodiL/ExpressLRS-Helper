/*
 * Unit tests for the on-screen joystick's geometry.
 *
 * The wasm sim tests prove the firmware reacts to a held key; these prove that
 * a pointer at a given place produces the key a real five-way switch would. The
 * mapping is the only new logic the joystick adds, and it is pure, so it is
 * tested here instead of through a browser.
 */
import test from 'node:test';
import assert from 'node:assert/strict';

import {
  JOYSTICK_DEAD_ZONE,
  JOYSTICK_KEYS,
  KNOB_TRAVEL,
  joystickKey,
  knobOffset,
} from '../js/joystick.js';

test('the joystick exposes exactly the five contacts of the switch', () => {
  assert.deepEqual(JOYSTICK_KEYS, ['up', 'down', 'left', 'right', 'center']);
});

test('a press in the middle selects, and does not tilt', () => {
  assert.equal(joystickKey(0, 0), 'center');
  // Well inside the zone, including the diagonals.
  assert.equal(joystickKey(1, -1), 'center');
  assert.equal(joystickKey(-3, 2), 'center');
});

test('the dead-zone edge is inclusive and one pixel past it tilts', () => {
  const d = JOYSTICK_DEAD_ZONE;
  assert.equal(joystickKey(0, -d), 'center');
  assert.equal(joystickKey(0, -(d + 1)), 'up');
  // The zone is round, not a square: a corner at 0.8d on both axes is still
  // inside it (distance 1.13d would not be, so pick a smaller pair).
  assert.equal(joystickKey(d * 0.5, d * 0.5), 'center');
  assert.equal(joystickKey(d, d), 'right');
});

test('the dominant axis wins, like the resistor ladder', () => {
  assert.equal(joystickKey(0, -40), 'up');
  assert.equal(joystickKey(0, 40), 'down');
  assert.equal(joystickKey(-40, 0), 'left');
  assert.equal(joystickKey(40, 0), 'right');
  assert.equal(joystickKey(30, -20), 'right');
  assert.equal(joystickKey(-20, 30), 'down');
  assert.equal(joystickKey(-30, 20), 'left');
  assert.equal(joystickKey(20, -30), 'up');
});

test('a tie on both axes resolves to the horizontal contact', () => {
  // The firmware reports one contact at a time; a diagonal must not be a sixth
  // state, and the choice has to be deterministic rather than sign-dependent.
  assert.equal(joystickKey(30, 30), 'right');
  assert.equal(joystickKey(-30, 30), 'left');
});

test('a missing or non-finite pointer does not crash', () => {
  assert.equal(joystickKey(Number.NaN, 0), 'center');
  assert.equal(joystickKey(0, Number.POSITIVE_INFINITY), 'center');
});

test('the knob tilts along one axis only, and returns to the middle', () => {
  assert.deepEqual(knobOffset('up'), { x: 0, y: -KNOB_TRAVEL });
  assert.deepEqual(knobOffset('down'), { x: 0, y: KNOB_TRAVEL });
  assert.deepEqual(knobOffset('left'), { x: -KNOB_TRAVEL, y: 0 });
  assert.deepEqual(knobOffset('right'), { x: KNOB_TRAVEL, y: 0 });
  assert.deepEqual(knobOffset('center'), { x: 0, y: 0 });
  // The knob has to stay inside the 120 px dish: 23 px radius + travel.
  assert.ok(KNOB_TRAVEL + 23 < 60, 'knob leaves the base');
});
