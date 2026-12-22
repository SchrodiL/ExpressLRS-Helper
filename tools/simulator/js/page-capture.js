/*
 * Firmware navigation timing shared by the theme editor and the Node tools
 * that capture clean default page screenshots.
 *
 * The firmware drives page transitions from its own key task. LEFT/RIGHT open
 * the carousel on key-down from the device page, but step between quick pages
 * on key-up after the debounce, and each step then runs a 200 ms (scaled by
 * the theme's animation speed) dissolve. Capturing before that dissolve has
 * finished leaves the orange frontier particles in the panel buffer, so the
 * helpers below wait for the real transition instead of guessing timestamps.
 * The module is DOM-free and runs in both the browser and Node.
 */

export const DEVICE_SCENE = 0;
export const QUICK_SCENE = 2;
export const MODE_CONFIRM_SCENE = 15;

const KEY_DELAY_MS = 20;
const KEY_HOLD_MS = 120;
const START_POLL_MS = 10;
const START_TIMEOUT_MS = 800;
const SLIDE_TIMEOUT_MS = 4000;

/*
 * Map the firmware's current scene to an editor page id. Returns null on
 * settings pages the editor does not expose.
 */
export function firmwareSceneId(sim, quickPageCount) {
  if (!sim) return null;
  const scene = sim.ex.sim_scene();
  if (scene === DEVICE_SCENE) return 'device';
  if (scene === QUICK_SCENE) {
    const page = sim.ex.sim_quick_page();
    if (Number.isInteger(page) && page >= 0 && page < quickPageCount) {
      return `quick${page}`;
    }
  }
  return null;
}

/*
 * The firmware is first of all a CRSF2 bridge: it boots into forwarding/monitor
 * mode, and the theme's pages live in settings mode. Enter settings mode the
 * way a user does: long-press CENTER to open the confirmation dialog, wait for
 * its particle transition, then confirm with a tap. Returns false when the
 * dialog never appeared (the caller then asks for a fresh boot).
 */
export function enterSettingsMode(sim) {
  if (!sim) return false;
  if (sim.ex.sim_monitor_mode() === 0) return true;
  // Confirmation uses a 220 ms dissolve + 260 ms assemble particle transition
  // at 100% speed. Scale that wait from the loaded theme and keep extra margin
  // past the key-release debounce so the particle frame is fully gone before
  // the caller captures the device page.
  const speed = Math.max(1, sim.ex.sim_theme_anim_speed() || 100);
  const settle = Math.max(800, Math.ceil(480 * 100 / speed) + 200);
  sim.longPress('center', sim.now + KEY_DELAY_MS);
  sim.step(sim.now + KEY_DELAY_MS + 900 + settle);
  if (sim.ex.sim_scene() !== MODE_CONFIRM_SCENE) return false;
  sim.press('center', sim.now + KEY_DELAY_MS);
  sim.step(sim.now + KEY_DELAY_MS + KEY_HOLD_MS + settle);
  return sim.ex.sim_monitor_mode() === 0;
}

/*
 * Tap LEFT/RIGHT once and wait until the resulting page dissolve has finished.
 * Returns true only when a transition actually started and settled; the panel
 * then holds the complete target page with no orange frontier particles.
 */
export function pressAndSettlePage(sim, key) {
  const beforeScene = sim.ex.sim_scene();
  const beforeQuick = sim.ex.sim_quick_page();
  const start = sim.now;
  sim.press(key, start + KEY_DELAY_MS);

  const startDeadline = start + KEY_DELAY_MS + START_TIMEOUT_MS;
  let started = false;
  while (sim.now < startDeadline) {
    sim.step(Math.min(sim.now + START_POLL_MS, startDeadline));
    const scene = sim.ex.sim_scene();
    const quick = sim.ex.sim_quick_page();
    if (sim.ex.sim_slide_active() || scene !== beforeScene || quick !== beforeQuick) {
      started = true;
      break;
    }
  }
  if (!started) return false;

  // The firmware clears slide_active and pushes the full target frame in the
  // same task step; polling until it clears avoids capturing a half-pushed
  // page regardless of the theme's animation speed.
  const slideDeadline = sim.now + SLIDE_TIMEOUT_MS;
  while (sim.ex.sim_slide_active() && sim.now < slideDeadline) {
    sim.step(Math.min(sim.now + START_POLL_MS, slideDeadline));
  }
  if (sim.ex.sim_slide_active()) return false;

  // One settled frame so the whole target page is in the panel buffer.
  sim.step(sim.now + 20);
  return true;
}
