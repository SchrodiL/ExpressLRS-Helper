package com.elrshelper.remote.ui

import android.app.Activity
import android.app.AlertDialog
import android.text.InputType
import android.view.ViewGroup
import android.view.WindowManager
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import com.elrshelper.remote.R
import com.elrshelper.remote.alert.AlertThresholds
import java.util.Locale
import kotlin.math.roundToInt

/** Simple threshold editor dialog backed by SharedPreferences via the Activity callback. */
object SettingsDialog {

    private class Field(
        val key: String,
        val label: String,
        val hint: String,
        val edit: EditText
    )

    fun show(activity: Activity, current: AlertThresholds, onSave: (AlertThresholds) -> Unit) {
        val ctx = activity
        val dp = { v: Int -> Ui.dp(ctx, v.toFloat()) }

        val box = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(4))
        }
        val scroll = ScrollView(ctx).apply {
            isFillViewport = false
            addView(box, ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        }

        val fields = ArrayList<Field>()

        fun addField(key: String, label: String, hintText: String, value: String, decimal: Boolean) {
            box.addView(TextView(ctx).apply {
                text = label
                textSize = 12f
                setTextColor(ctx.getColor(R.color.text_secondary))
                setPadding(0, dp(10), 0, dp(4))
            })
            val edit = EditText(ctx).apply {
                setBackgroundResource(R.drawable.bg_input)
                setTextColor(ctx.getColor(R.color.text_primary))
                setHintTextColor(ctx.getColor(R.color.text_muted))
                textSize = 15f
                hint = hintText
                setText(value)
                setSelection(value.length)
                inputType = if (decimal) InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
                else InputType.TYPE_CLASS_NUMBER
                layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(46))
                setPadding(dp(12), 0, dp(12), 0)
                isSingleLine = true
            }
            fields.add(Field(key, label, hintText, edit))
            box.addView(edit)
        }

        fun fillFields(t: AlertThresholds) {
            val map = mapOf(
                "lowLq" to t.lowLq.toString(),
                "lowRssi" to t.lowRssi.toString(),
                "lowBatteryPct" to t.lowBatteryPct.toString(),
                "lowBatteryCellV" to String.format(Locale.US, "%.2f", t.lowBatteryCellMv / 1000f),
                "criticalBatteryPct" to t.criticalBatteryPct.toString(),
                "criticalBatteryCellV" to String.format(Locale.US, "%.2f", t.criticalBatteryCellMv / 1000f),
                "cooldownS" to (t.cooldownMs / 1000L).toString(),
                "criticalCooldownS" to (t.criticalCooldownMs / 1000L).toString()
            )
            for (f in fields) {
                val v = map[f.key] ?: continue
                f.edit.setText(v)
                f.edit.error = null
            }
        }

        addField("lowLq", "低 LQ 告警阈值（%）", "1–100，默认 70", current.lowLq.toString(), false)
        addField("lowRssi", "低 RSSI 告警阈值", "有源天线 RSSI 幅值高于阈值时告警（越大越弱），1–255，默认 90", current.lowRssi.toString(), false)
        addField(
            "lowBatteryPct", "低电量百分比（%）", "0–100，默认 25",
            current.lowBatteryPct.toString(), false
        )
        addField(
            "lowBatteryCellV", "低电量单芯电压（V）", "2.5–4.5，默认 3.50（需电芯数 > 0）",
            String.format(Locale.US, "%.2f", current.lowBatteryCellMv / 1000f), true
        )
        addField(
            "criticalBatteryPct", "严重低电量百分比（%）", "0–100，默认 10；优先于低电量告警",
            current.criticalBatteryPct.toString(), false
        )
        addField(
            "criticalBatteryCellV", "严重低电量单芯电压（V）", "2.5–4.5，默认 3.30",
            String.format(Locale.US, "%.2f", current.criticalBatteryCellMv / 1000f), true
        )
        addField("cooldownS", "告警冷却时间（秒）", "1–120，默认 10", (current.cooldownMs / 1000L).toString(), false)
        addField(
            "criticalCooldownS", "严重低电量冷却时间（秒）", "1–120，默认 15",
            (current.criticalCooldownMs / 1000L).toString(), false
        )

        val dialog = AlertDialog.Builder(ctx)
            .setTitle("语音告警阈值")
            .setView(scroll)
            .setPositiveButton("保存", null)
            .setNegativeButton("取消", null)
            .setNeutralButton("恢复默认", null)
            .create()

        dialog.setOnShowListener {
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                parse(fields)?.let { parsed ->
                    onSave(parsed)
                    dialog.dismiss()
                }
            }
            dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener {
                fillFields(AlertThresholds())
                Toast.makeText(ctx, "已填入默认值，点击“保存”生效", Toast.LENGTH_SHORT).show()
            }
        }
        dialog.show()
        dialog.window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
    }

    private fun parse(fields: List<Field>): AlertThresholds? {
        fun Field.intIn(label: String, min: Int, max: Int): Int? {
            val v = edit.text.toString().trim().toIntOrNull()
            if (v == null || v < min || v > max) {
                edit.error = "请输入 $min–$max 的整数"
                edit.requestFocus()
                return null
            }
            return v
        }

        val lowLq = fields.first { it.key == "lowLq" }.intIn("低 LQ", 1, 100) ?: return null
        val lowRssi = fields.first { it.key == "lowRssi" }.intIn("低 RSSI", 1, 255) ?: return null
        val lowPct = fields.first { it.key == "lowBatteryPct" }.intIn("低电量", 0, 100) ?: return null
        val critPct = fields.first { it.key == "criticalBatteryPct" }.intIn("严重低电量", 0, 100) ?: return null
        val cooldown = fields.first { it.key == "cooldownS" }.intIn("冷却", 1, 120) ?: return null
        val critCooldown = fields.first { it.key == "criticalCooldownS" }.intIn("严重冷却", 1, 120) ?: return null

        fun Field.volts(): Int? {
            val v = edit.text.toString().trim().replace(',', '.').toDoubleOrNull()
            if (v == null || v < 2.5 || v > 4.5) {
                edit.error = "请输入 2.5–4.5 的电压"
                edit.requestFocus()
                return null
            }
            return (v * 1000.0).roundToInt()
        }

        val lowCellMv = fields.first { it.key == "lowBatteryCellV" }.volts() ?: return null
        val critCellMv = fields.first { it.key == "criticalBatteryCellV" }.volts() ?: return null
        if (critPct > lowPct) {
            fields.first { it.key == "criticalBatteryPct" }.edit.error = "严重阈值不应高于低电量阈值"
            return null
        }
        if (critCellMv > lowCellMv) {
            fields.first { it.key == "criticalBatteryCellV" }.edit.error = "严重电压阈值不应高于低电量阈值"
            return null
        }
        return AlertThresholds(
            lowLq = lowLq,
            lowRssi = lowRssi,
            lowBatteryPct = lowPct,
            criticalBatteryPct = critPct,
            lowBatteryCellMv = lowCellMv,
            criticalBatteryCellMv = critCellMv,
            cooldownMs = cooldown * 1000L,
            criticalCooldownMs = critCooldown * 1000L
        )
    }
}
