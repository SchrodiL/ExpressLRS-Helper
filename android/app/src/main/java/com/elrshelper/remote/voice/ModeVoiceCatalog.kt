package com.elrshelper.remote.voice

import com.elrshelper.remote.R
import java.util.Locale

/** Voice language for mode announcements. EdgeTX speech packs are bundled for both. */
enum class VoiceLanguage(val id: String, val label: String) {
    ZH("zh", "中文"),
    EN("en", "English");

    companion object {
        fun fromId(id: String?): VoiceLanguage = entries.firstOrNull { it.id == id } ?: ZH
    }
}

enum class ModeClipKind { NONE, GENERIC, MODE }

data class ModeVoiceClip(val id: String, val label: String, val kind: ModeClipKind)

/**
 * Bundled on/off announcement clips derived from the EdgeTX v2.12.3 SD-card
 * sound packs (GPL-2.0). Source clips are 16 kHz mono 16-bit PCM WAV; the
 * on/off clips for a mode are concatenated offline with an 80 ms gap.
 *
 * Clip IDs are semantic so the user can pick any phrase for either state; the
 * global [VoiceLanguage] chooses which language's raw resource is played.
 */
object ModeVoiceCatalog {
    const val NO_CLIP = "none"
    const val GENERIC_ON = "generic_on"
    const val GENERIC_OFF = "generic_off"

    val choices: List<ModeVoiceClip> = listOf(
        ModeVoiceClip("none", "不播报音频（仅振动）", ModeClipKind.NONE),
        ModeVoiceClip("generic_on", "通用提示 · 开", ModeClipKind.GENERIC),
        ModeVoiceClip("generic_off", "通用提示 · 关", ModeClipKind.GENERIC),
        ModeVoiceClip("arm_mode", "解锁 ARM · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("arm_on", "解锁 ARM · 开", ModeClipKind.MODE),
        ModeVoiceClip("arm_off", "解锁 ARM · 关", ModeClipKind.MODE),
        ModeVoiceClip("angle_mode", "自稳 ANGLE · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("angle_on", "自稳 ANGLE · 开", ModeClipKind.MODE),
        ModeVoiceClip("angle_off", "自稳 ANGLE · 关", ModeClipKind.MODE),
        ModeVoiceClip("horizon_mode", "半自稳 HORIZON · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("horizon_on", "半自稳 HORIZON · 开", ModeClipKind.MODE),
        ModeVoiceClip("horizon_off", "半自稳 HORIZON · 关", ModeClipKind.MODE),
        ModeVoiceClip("acro_mode", "手动 ACRO · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("acro_on", "手动 ACRO · 开", ModeClipKind.MODE),
        ModeVoiceClip("acro_off", "手动 ACRO · 关", ModeClipKind.MODE),
        ModeVoiceClip("airmode_mode", "空中 AIR MODE · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("airmode_on", "空中 AIR MODE · 开", ModeClipKind.MODE),
        ModeVoiceClip("airmode_off", "空中 AIR MODE · 关", ModeClipKind.MODE),
        ModeVoiceClip("althold_mode", "定高 ALTHOLD · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("althold_on", "定高 ALTHOLD · 开", ModeClipKind.MODE),
        ModeVoiceClip("althold_off", "定高 ALTHOLD · 关", ModeClipKind.MODE),
        ModeVoiceClip("nav_althold_mode", "导航定高 NAV ALTHOLD · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("nav_althold_on", "导航定高 NAV ALTHOLD · 开", ModeClipKind.MODE),
        ModeVoiceClip("nav_althold_off", "导航定高 NAV ALTHOLD · 关", ModeClipKind.MODE),
        ModeVoiceClip("poshold_mode", "定点 POS HOLD · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("poshold_on", "定点 POS HOLD · 开", ModeClipKind.MODE),
        ModeVoiceClip("poshold_off", "定点 POS HOLD · 关", ModeClipKind.MODE),
        ModeVoiceClip("nav_poshold_mode", "导航定点 NAV POS HOLD · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("nav_poshold_on", "导航定点 NAV POS HOLD · 开", ModeClipKind.MODE),
        ModeVoiceClip("nav_poshold_off", "导航定点 NAV POS HOLD · 关", ModeClipKind.MODE),
        ModeVoiceClip("rth_mode", "返航 RTH · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("rth_on", "返航 RTH · 开", ModeClipKind.MODE),
        ModeVoiceClip("rth_off", "返航 RTH · 关", ModeClipKind.MODE),
        ModeVoiceClip("nav_rth_mode", "导航返航 NAV RTH · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("nav_rth_on", "导航返航 NAV RTH · 开", ModeClipKind.MODE),
        ModeVoiceClip("nav_rth_off", "导航返航 NAV RTH · 关", ModeClipKind.MODE),
        ModeVoiceClip("waypoint_mode", "航点 WAYPOINT · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("waypoint_on", "航点 WAYPOINT · 开", ModeClipKind.MODE),
        ModeVoiceClip("waypoint_off", "航点 WAYPOINT · 关", ModeClipKind.MODE),
        ModeVoiceClip("nav_wp_mode", "导航航点 NAV WP · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("nav_wp_on", "导航航点 NAV WP · 开", ModeClipKind.MODE),
        ModeVoiceClip("nav_wp_off", "导航航点 NAV WP · 关", ModeClipKind.MODE),
        ModeVoiceClip("nav_cruise_mode", "导航巡航 NAV CRUISE · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("nav_cruise_on", "导航巡航 NAV CRUISE · 开", ModeClipKind.MODE),
        ModeVoiceClip("nav_cruise_off", "导航巡航 NAV CRUISE · 关", ModeClipKind.MODE),
        ModeVoiceClip("cruise_mode", "巡航 CRUISE · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("cruise_on", "巡航 CRUISE · 开", ModeClipKind.MODE),
        ModeVoiceClip("cruise_off", "巡航 CRUISE · 关", ModeClipKind.MODE),
        ModeVoiceClip("course_hold_mode", "巡航保持 COURSE HOLD · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("course_hold_on", "巡航保持 COURSE HOLD · 开", ModeClipKind.MODE),
        ModeVoiceClip("course_hold_off", "巡航保持 COURSE HOLD · 关", ModeClipKind.MODE),
        ModeVoiceClip("nav_course_hold_mode", "导航巡航保持 NAV COURSE HOLD · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("nav_course_hold_on", "导航巡航保持 NAV COURSE HOLD · 开", ModeClipKind.MODE),
        ModeVoiceClip("nav_course_hold_off", "导航巡航保持 NAV COURSE HOLD · 关", ModeClipKind.MODE),
        ModeVoiceClip("manual_mode", "手动 MANUAL · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("manual_on", "手动 MANUAL · 开", ModeClipKind.MODE),
        ModeVoiceClip("manual_off", "手动 MANUAL · 关", ModeClipKind.MODE),
        ModeVoiceClip("launch_mode", "抛飞 LAUNCH · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("launch_on", "抛飞 LAUNCH · 开", ModeClipKind.MODE),
        ModeVoiceClip("launch_off", "抛飞 LAUNCH · 关", ModeClipKind.MODE),
        ModeVoiceClip("turtle_mode", "反乌龟 TURTLE · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("turtle_on", "反乌龟 TURTLE · 开", ModeClipKind.MODE),
        ModeVoiceClip("turtle_off", "反乌龟 TURTLE · 关", ModeClipKind.MODE),
        ModeVoiceClip("flip_mode", "翻滚 FLIP · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("flip_on", "翻滚 FLIP · 开", ModeClipKind.MODE),
        ModeVoiceClip("flip_off", "翻滚 FLIP · 关", ModeClipKind.MODE),
        ModeVoiceClip("stabilize_mode", "自稳 STABILIZE · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("stabilize_on", "自稳 STABILIZE · 开", ModeClipKind.MODE),
        ModeVoiceClip("stabilize_off", "自稳 STABILIZE · 关", ModeClipKind.MODE),
        ModeVoiceClip("level_mode", "水平 LEVEL · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("level_on", "水平 LEVEL · 开", ModeClipKind.MODE),
        ModeVoiceClip("level_off", "水平 LEVEL · 关", ModeClipKind.MODE),
        ModeVoiceClip("normal_mode", "正常 NORMAL · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("normal_on", "正常 NORMAL · 开", ModeClipKind.MODE),
        ModeVoiceClip("normal_off", "正常 NORMAL · 关", ModeClipKind.MODE),
        ModeVoiceClip("heading_hold_mode", "锁定航向 HEADING HOLD · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("heading_hold_on", "锁定航向 HEADING HOLD · 开", ModeClipKind.MODE),
        ModeVoiceClip("heading_hold_off", "锁定航向 HEADING HOLD · 关", ModeClipKind.MODE),
        ModeVoiceClip("landing_mode", "降落 LANDING · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("landing_on", "降落 LANDING · 开", ModeClipKind.MODE),
        ModeVoiceClip("landing_off", "降落 LANDING · 关", ModeClipKind.MODE),
        ModeVoiceClip("prearm_mode", "预解锁 PREARM · 仅模式", ModeClipKind.MODE),
        ModeVoiceClip("prearm_on", "预解锁 PREARM · 开", ModeClipKind.MODE),
        ModeVoiceClip("prearm_off", "预解锁 PREARM · 关", ModeClipKind.MODE)
    )

    private val choicesById: Map<String, ModeVoiceClip> = choices.associateBy { it.id }
    val clipIds: Set<String> = choicesById.keys

    private val rawZh: Map<String, Int> = mapOf(
        "generic_on" to R.raw.mode_zh_on,
        "generic_off" to R.raw.mode_zh_off,
        "arm_mode" to R.raw.mode_zh_arm,
        "arm_on" to R.raw.mode_zh_arm_on,
        "arm_off" to R.raw.mode_zh_arm_off,
        "angle_mode" to R.raw.mode_zh_angle,
        "angle_on" to R.raw.mode_zh_angle_on,
        "angle_off" to R.raw.mode_zh_angle_off,
        "horizon_mode" to R.raw.mode_zh_horizon,
        "horizon_on" to R.raw.mode_zh_horizon_on,
        "horizon_off" to R.raw.mode_zh_horizon_off,
        "acro_mode" to R.raw.mode_zh_acro,
        "acro_on" to R.raw.mode_zh_acro_on,
        "acro_off" to R.raw.mode_zh_acro_off,
        "airmode_mode" to R.raw.mode_zh_airmode,
        "airmode_on" to R.raw.mode_zh_airmode_on,
        "airmode_off" to R.raw.mode_zh_airmode_off,
        "althold_mode" to R.raw.mode_zh_althold,
        "althold_on" to R.raw.mode_zh_althold_on,
        "althold_off" to R.raw.mode_zh_althold_off,
        "nav_althold_mode" to R.raw.mode_zh_nav_althold,
        "nav_althold_on" to R.raw.mode_zh_nav_althold_on,
        "nav_althold_off" to R.raw.mode_zh_nav_althold_off,
        "poshold_mode" to R.raw.mode_zh_poshold,
        "poshold_on" to R.raw.mode_zh_poshold_on,
        "poshold_off" to R.raw.mode_zh_poshold_off,
        "nav_poshold_mode" to R.raw.mode_zh_nav_poshold,
        "nav_poshold_on" to R.raw.mode_zh_nav_poshold_on,
        "nav_poshold_off" to R.raw.mode_zh_nav_poshold_off,
        "rth_mode" to R.raw.mode_zh_rth,
        "rth_on" to R.raw.mode_zh_rth_on,
        "rth_off" to R.raw.mode_zh_rth_off,
        "nav_rth_mode" to R.raw.mode_zh_nav_rth,
        "nav_rth_on" to R.raw.mode_zh_nav_rth_on,
        "nav_rth_off" to R.raw.mode_zh_nav_rth_off,
        "waypoint_mode" to R.raw.mode_zh_waypoint,
        "waypoint_on" to R.raw.mode_zh_waypoint_on,
        "waypoint_off" to R.raw.mode_zh_waypoint_off,
        "nav_wp_mode" to R.raw.mode_zh_nav_wp,
        "nav_wp_on" to R.raw.mode_zh_nav_wp_on,
        "nav_wp_off" to R.raw.mode_zh_nav_wp_off,
        "nav_cruise_mode" to R.raw.mode_zh_nav_cruise,
        "nav_cruise_on" to R.raw.mode_zh_nav_cruise_on,
        "nav_cruise_off" to R.raw.mode_zh_nav_cruise_off,
        "cruise_mode" to R.raw.mode_zh_cruise,
        "cruise_on" to R.raw.mode_zh_cruise_on,
        "cruise_off" to R.raw.mode_zh_cruise_off,
        "course_hold_mode" to R.raw.mode_zh_course_hold,
        "course_hold_on" to R.raw.mode_zh_course_hold_on,
        "course_hold_off" to R.raw.mode_zh_course_hold_off,
        "nav_course_hold_mode" to R.raw.mode_zh_nav_course_hold,
        "nav_course_hold_on" to R.raw.mode_zh_nav_course_hold_on,
        "nav_course_hold_off" to R.raw.mode_zh_nav_course_hold_off,
        "manual_mode" to R.raw.mode_zh_manual,
        "manual_on" to R.raw.mode_zh_manual_on,
        "manual_off" to R.raw.mode_zh_manual_off,
        "launch_mode" to R.raw.mode_zh_launch,
        "launch_on" to R.raw.mode_zh_launch_on,
        "launch_off" to R.raw.mode_zh_launch_off,
        "turtle_mode" to R.raw.mode_zh_turtle,
        "turtle_on" to R.raw.mode_zh_turtle_on,
        "turtle_off" to R.raw.mode_zh_turtle_off,
        "flip_mode" to R.raw.mode_zh_flip,
        "flip_on" to R.raw.mode_zh_flip_on,
        "flip_off" to R.raw.mode_zh_flip_off,
        "stabilize_mode" to R.raw.mode_zh_stabilize,
        "stabilize_on" to R.raw.mode_zh_stabilize_on,
        "stabilize_off" to R.raw.mode_zh_stabilize_off,
        "level_mode" to R.raw.mode_zh_level,
        "level_on" to R.raw.mode_zh_level_on,
        "level_off" to R.raw.mode_zh_level_off,
        "normal_mode" to R.raw.mode_zh_normal,
        "normal_on" to R.raw.mode_zh_normal_on,
        "normal_off" to R.raw.mode_zh_normal_off,
        "heading_hold_mode" to R.raw.mode_zh_heading_hold,
        "heading_hold_on" to R.raw.mode_zh_heading_hold_on,
        "heading_hold_off" to R.raw.mode_zh_heading_hold_off,
        "landing_mode" to R.raw.mode_zh_landing,
        "landing_on" to R.raw.mode_zh_landing_on,
        "landing_off" to R.raw.mode_zh_landing_off,
        "prearm_mode" to R.raw.mode_zh_prearm,
        "prearm_on" to R.raw.mode_zh_prearm_on,
        "prearm_off" to R.raw.mode_zh_prearm_off
    )
    private val rawEn: Map<String, Int> = mapOf(
        "generic_on" to R.raw.mode_en_on,
        "generic_off" to R.raw.mode_en_off,
        "arm_mode" to R.raw.mode_en_arm,
        "arm_on" to R.raw.mode_en_arm_on,
        "arm_off" to R.raw.mode_en_arm_off,
        "angle_mode" to R.raw.mode_en_angle,
        "angle_on" to R.raw.mode_en_angle_on,
        "angle_off" to R.raw.mode_en_angle_off,
        "horizon_mode" to R.raw.mode_en_horizon,
        "horizon_on" to R.raw.mode_en_horizon_on,
        "horizon_off" to R.raw.mode_en_horizon_off,
        "acro_mode" to R.raw.mode_en_acro,
        "acro_on" to R.raw.mode_en_acro_on,
        "acro_off" to R.raw.mode_en_acro_off,
        "airmode_mode" to R.raw.mode_en_airmode,
        "airmode_on" to R.raw.mode_en_airmode_on,
        "airmode_off" to R.raw.mode_en_airmode_off,
        "althold_mode" to R.raw.mode_en_althold,
        "althold_on" to R.raw.mode_en_althold_on,
        "althold_off" to R.raw.mode_en_althold_off,
        "nav_althold_mode" to R.raw.mode_en_nav_althold,
        "nav_althold_on" to R.raw.mode_en_nav_althold_on,
        "nav_althold_off" to R.raw.mode_en_nav_althold_off,
        "poshold_mode" to R.raw.mode_en_poshold,
        "poshold_on" to R.raw.mode_en_poshold_on,
        "poshold_off" to R.raw.mode_en_poshold_off,
        "nav_poshold_mode" to R.raw.mode_en_nav_poshold,
        "nav_poshold_on" to R.raw.mode_en_nav_poshold_on,
        "nav_poshold_off" to R.raw.mode_en_nav_poshold_off,
        "rth_mode" to R.raw.mode_en_rth,
        "rth_on" to R.raw.mode_en_rth_on,
        "rth_off" to R.raw.mode_en_rth_off,
        "nav_rth_mode" to R.raw.mode_en_nav_rth,
        "nav_rth_on" to R.raw.mode_en_nav_rth_on,
        "nav_rth_off" to R.raw.mode_en_nav_rth_off,
        "waypoint_mode" to R.raw.mode_en_waypoint,
        "waypoint_on" to R.raw.mode_en_waypoint_on,
        "waypoint_off" to R.raw.mode_en_waypoint_off,
        "nav_wp_mode" to R.raw.mode_en_nav_wp,
        "nav_wp_on" to R.raw.mode_en_nav_wp_on,
        "nav_wp_off" to R.raw.mode_en_nav_wp_off,
        "nav_cruise_mode" to R.raw.mode_en_nav_cruise,
        "nav_cruise_on" to R.raw.mode_en_nav_cruise_on,
        "nav_cruise_off" to R.raw.mode_en_nav_cruise_off,
        "cruise_mode" to R.raw.mode_en_cruise,
        "cruise_on" to R.raw.mode_en_cruise_on,
        "cruise_off" to R.raw.mode_en_cruise_off,
        "course_hold_mode" to R.raw.mode_en_course_hold,
        "course_hold_on" to R.raw.mode_en_course_hold_on,
        "course_hold_off" to R.raw.mode_en_course_hold_off,
        "nav_course_hold_mode" to R.raw.mode_en_nav_course_hold,
        "nav_course_hold_on" to R.raw.mode_en_nav_course_hold_on,
        "nav_course_hold_off" to R.raw.mode_en_nav_course_hold_off,
        "manual_mode" to R.raw.mode_en_manual,
        "manual_on" to R.raw.mode_en_manual_on,
        "manual_off" to R.raw.mode_en_manual_off,
        "launch_mode" to R.raw.mode_en_launch,
        "launch_on" to R.raw.mode_en_launch_on,
        "launch_off" to R.raw.mode_en_launch_off,
        "turtle_mode" to R.raw.mode_en_turtle,
        "turtle_on" to R.raw.mode_en_turtle_on,
        "turtle_off" to R.raw.mode_en_turtle_off,
        "flip_mode" to R.raw.mode_en_flip,
        "flip_on" to R.raw.mode_en_flip_on,
        "flip_off" to R.raw.mode_en_flip_off,
        "stabilize_mode" to R.raw.mode_en_stabilize,
        "stabilize_on" to R.raw.mode_en_stabilize_on,
        "stabilize_off" to R.raw.mode_en_stabilize_off,
        "level_mode" to R.raw.mode_en_level,
        "level_on" to R.raw.mode_en_level_on,
        "level_off" to R.raw.mode_en_level_off,
        "normal_mode" to R.raw.mode_en_normal,
        "normal_on" to R.raw.mode_en_normal_on,
        "normal_off" to R.raw.mode_en_normal_off,
        "heading_hold_mode" to R.raw.mode_en_heading_hold,
        "heading_hold_on" to R.raw.mode_en_heading_hold_on,
        "heading_hold_off" to R.raw.mode_en_heading_hold_off,
        "landing_mode" to R.raw.mode_en_landing,
        "landing_on" to R.raw.mode_en_landing_on,
        "landing_off" to R.raw.mode_en_landing_off,
        "prearm_mode" to R.raw.mode_en_prearm,
        "prearm_on" to R.raw.mode_en_prearm_on,
        "prearm_off" to R.raw.mode_en_prearm_off
    )

    private val modeLabels: Map<String, String> = mapOf(
        "arm" to "解锁 ARM",
        "angle" to "自稳 ANGLE",
        "horizon" to "半自稳 HORIZON",
        "acro" to "手动 ACRO",
        "airmode" to "空中 AIR MODE",
        "althold" to "定高 ALTHOLD",
        "nav_althold" to "导航定高 NAV ALTHOLD",
        "poshold" to "定点 POS HOLD",
        "nav_poshold" to "导航定点 NAV POS HOLD",
        "rth" to "返航 RTH",
        "nav_rth" to "导航返航 NAV RTH",
        "waypoint" to "航点 WAYPOINT",
        "nav_wp" to "导航航点 NAV WP",
        "nav_cruise" to "导航巡航 NAV CRUISE",
        "cruise" to "巡航 CRUISE",
        "course_hold" to "巡航保持 COURSE HOLD",
        "nav_course_hold" to "导航巡航保持 NAV COURSE HOLD",
        "manual" to "手动 MANUAL",
        "launch" to "抛飞 LAUNCH",
        "turtle" to "反乌龟 TURTLE",
        "flip" to "翻滚 FLIP",
        "stabilize" to "自稳 STABILIZE",
        "level" to "水平 LEVEL",
        "normal" to "正常 NORMAL",
        "heading_hold" to "锁定航向 HEADING HOLD",
        "landing" to "降落 LANDING",
        "prearm" to "预解锁 PREARM"
    )

    private val modeKeyByName: Map<String, String> = mapOf(
        "ARM" to "arm",
        "ANGLE" to "angle",
        "ANGLE MODE" to "angle",
        "HORIZON" to "horizon",
        "HORIZON MODE" to "horizon",
        "ACRO" to "acro",
        "ACRO MODE" to "acro",
        "ACRO TRAINER" to "acro",
        "AIR MODE" to "airmode",
        "AIRMODE" to "airmode",
        "ALTHOLD" to "althold",
        "ALT HOLD" to "althold",
        "ALTITUDE HOLD" to "althold",
        "ALTITUDE HOLD MODE" to "althold",
        "NAV ALTHOLD" to "nav_althold",
        "NAV ALT HOLD" to "nav_althold",
        "POS HOLD" to "poshold",
        "POSHOLD" to "poshold",
        "POSITION HOLD" to "poshold",
        "NAV POSHOLD" to "nav_poshold",
        "NAV POS HOLD" to "nav_poshold",
        "NAV POSITION HOLD" to "nav_poshold",
        "RTH" to "rth",
        "RETURN TO HOME" to "rth",
        "NAV RTH" to "nav_rth",
        "NAV RETURN TO HOME" to "nav_rth",
        "WAYPOINT" to "waypoint",
        "NAV WP" to "nav_wp",
        "NAV WAYPOINT" to "nav_wp",
        "WP" to "nav_wp",
        "NAV CRUISE" to "nav_cruise",
        "CRUISE" to "cruise",
        "COURSE HOLD" to "course_hold",
        "NAV COURSE HOLD" to "nav_course_hold",
        "MANUAL" to "manual",
        "MANUAL MODE" to "manual",
        "LAUNCH" to "launch",
        "LAUNCH MODE" to "launch",
        "LAUNCH CONTROL" to "launch",
        "NAV LAUNCH" to "launch",
        "TURTLE" to "turtle",
        "TURTLE MODE" to "turtle",
        "FLIP OVER AFTER CRASH" to "turtle",
        "CRASH FLIP" to "turtle",
        "FLIP AFTER CRASH" to "turtle",
        "FLIP" to "flip",
        "STABILIZE" to "stabilize",
        "STABILISE" to "stabilize",
        "STABILIZE MODE" to "stabilize",
        "STABILISE MODE" to "stabilize",
        "STABILIZER" to "stabilize",
        "STABILISER" to "stabilize",
        "LEVEL" to "level",
        "LEVEL MODE" to "level",
        "NORMAL" to "normal",
        "NORMAL MODE" to "normal",
        "HEADING HOLD" to "heading_hold",
        "HEADING LOCK" to "heading_hold",
        "LANDING" to "landing",
        "LANDING MODE" to "landing",
        "LAND" to "landing",
        "PREARM" to "prearm",
        "PRE-ARM" to "prearm",
        "PRE ARM" to "prearm",
    )

    fun exists(clipId: String): Boolean = clipId in choicesById
    fun isNoClip(clipId: String): Boolean = clipId == NO_CLIP
    fun label(clipId: String): String = choicesById[clipId]?.label ?: clipId

    fun rawRes(clipId: String, language: VoiceLanguage): Int? = when (language) {
        VoiceLanguage.ZH -> rawZh[clipId]
        VoiceLanguage.EN -> rawEn[clipId]
    }

    fun rawResources(language: VoiceLanguage): List<Int> = when (language) {
        VoiceLanguage.ZH -> rawZh.values.toList()
        VoiceLanguage.EN -> rawEn.values.toList()
    }

    fun normalizeModeName(name: String): String =
        name.trim().uppercase(Locale.US).split(' ', '\t', '\n', '\r')
            .filter { it.isNotEmpty() }
            .joinToString(" ")

    /** Catalog key for an FC box name (e.g. "POS HOLD" -> "poshold"), or null. */
    fun modeKeyForName(name: String): String? = modeKeyByName[normalizeModeName(name)]

    /** Clip ID that speaks only the mode name (no on/off suffix), or null for unknown modes. */
    fun modeOnlyClipId(modeName: String): String? =
        modeKeyForName(modeName)?.let { "${it}_mode" }

    fun defaultOnClipId(modeName: String): String =
        modeKeyForName(modeName)?.let { "${it}_on" } ?: GENERIC_ON

    fun defaultOffClipId(modeName: String): String =
        modeKeyForName(modeName)?.let { "${it}_off" } ?: GENERIC_OFF

    fun modeLabel(modeKey: String): String = modeLabels[modeKey] ?: modeKey

    /** Validate/repair a persisted clip choice; unknown IDs fall back to the mode default. */
    fun repairClipId(clipId: String, modeName: String, on: Boolean): String =
        if (exists(clipId)) clipId else if (on) defaultOnClipId(modeName) else defaultOffClipId(modeName)
}
