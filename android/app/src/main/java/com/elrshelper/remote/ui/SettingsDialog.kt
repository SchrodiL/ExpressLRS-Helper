package com.elrshelper.remote.ui

import android.app.Activity
import android.app.AlertDialog
import android.graphics.drawable.ColorDrawable
import android.text.InputType
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Spinner
import android.widget.TextView
import android.widget.Toast
import com.elrshelper.remote.R
import com.elrshelper.remote.alert.AlertIds
import com.elrshelper.remote.alert.AlertRepeatMode
import com.elrshelper.remote.alert.AlertThresholds
import java.util.Locale
import kotlin.math.roundToInt

/** Simple threshold editor dialog backed by SharedPreferences via the Activity callback. */
object SettingsDialog {

    private class Field(
        val key: String,
        val edit: EditText,
        val labelView: TextView
    )

    private class RepeatUi(
        val modeSpinner: Spinner,
        val intervalField: Field,
        val countField: Field
    )

    private val repeatModeLabels = listOf("持续", "单次")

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

        fun addField(key: String, label: String, hintText: String, value: String, decimal: Boolean): Field {
            val labelView = TextView(ctx).apply {
                text = label
                textSize = 12f
                setTextColor(ctx.getColor(R.color.text_secondary))
                setPadding(0, dp(10), 0, dp(4))
            }
            box.addView(labelView)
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
            val field = Field(key, edit, labelView)
            fields.add(field)
            box.addView(edit)
            return field
        }

        fun updateRepeatVisibility(ui: RepeatUi) {
            val single = ui.modeSpinner.selectedItemPosition == 1
            val intervalVis = if (single) View.GONE else View.VISIBLE
            val countVis = if (single) View.VISIBLE else View.GONE
            ui.intervalField.labelView.visibility = intervalVis
            ui.intervalField.edit.visibility = intervalVis
            ui.countField.labelView.visibility = countVis
            ui.countField.edit.visibility = countVis
        }

        fun addRepeatSection(
            title: String,
            mode: AlertRepeatMode,
            intervalS: Int,
            count: Int,
            intervalDefault: Int
        ): RepeatUi {
            box.addView(TextView(ctx).apply {
                text = title
                textSize = 13f
                setTextColor(ctx.getColor(R.color.accent))
                setPadding(0, dp(14), 0, dp(4))
            })
            val modeLabel = TextView(ctx).apply {
                text = "重复方式"
                textSize = 12f
                setTextColor(ctx.getColor(R.color.text_secondary))
                setPadding(0, dp(6), 0, dp(4))
            }
            box.addView(modeLabel)
            val adapter = ArrayAdapter(ctx, R.layout.item_spinner_selected, android.R.id.text1, repeatModeLabels)
            adapter.setDropDownViewResource(R.layout.item_spinner_dropdown)
            val spinner = Spinner(ctx).apply {
                this.adapter = adapter
                background = ctx.getDrawable(R.drawable.bg_input)
                setPopupBackgroundDrawable(ColorDrawable(ctx.getColor(R.color.bg_card)))
                layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(46))
                setSelection(if (mode == AlertRepeatMode.SINGLE) 1 else 0, false)
            }
            box.addView(spinner)
            val intervalField = addField(
                "cooldownS_$title", "持续播报间隔（秒）", "1–120，默认 $intervalDefault",
                intervalS.toString(), false
            )
            val countField = addField(
                "repeatCount_$title", "单次播报次数（次）", "1–${AlertIds.MAX_REPEAT_COUNT}，默认 1",
                count.toString(), false
            )
            val repeatUi = RepeatUi(spinner, intervalField, countField)
            spinner.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                override fun onNothingSelected(parent: AdapterView<*>?) {}
                override fun onItemSelected(parent: AdapterView<*>?, view: View?, position: Int, id: Long) {
                    updateRepeatVisibility(repeatUi)
                }
            }
            updateRepeatVisibility(repeatUi)
            return repeatUi
        }

        addField("lowLq", "低 LQ 告警阈值（%）", "1–100，默认 70", current.lowLq.toString(), false)
        addField("lowRssi", "低 RSSI 告警阈值", "有源天线 RSSI 幅值高于阈值时告警（越大越弱），1–255，默认 90", current.lowRssi.toString(), false)
        addField(
            "lowBatteryCellV", "低电量单芯电压（V）", "2.5–4.5，默认 3.50（需电芯数 > 0）",
            String.format(Locale.US, "%.2f", current.lowBatteryCellMv / 1000f), true
        )
        addField(
            "criticalBatteryCellV", "严重低电量单芯电压（V）", "2.5–4.5，默认 3.30；优先于低电量告警",
            String.format(Locale.US, "%.2f", current.criticalBatteryCellMv / 1000f), true
        )
        val generalRepeat = addRepeatSection(
            "告警重复",
            current.alertRepeatMode,
            (current.cooldownMs / 1000L).toInt(),
            current.alertRepeatCount,
            (AlertThresholds().cooldownMs / 1000L).toInt()
        )
        val criticalRepeat = addRepeatSection(
            "严重低电量重复",
            current.criticalRepeatMode,
            (current.criticalCooldownMs / 1000L).toInt(),
            current.criticalRepeatCount,
            (AlertThresholds().criticalCooldownMs / 1000L).toInt()
        )

        fun fillFields(t: AlertThresholds) {
            val map = mapOf(
                "lowLq" to t.lowLq.toString(),
                "lowRssi" to t.lowRssi.toString(),
                "lowBatteryCellV" to String.format(Locale.US, "%.2f", t.lowBatteryCellMv / 1000f),
                "criticalBatteryCellV" to String.format(Locale.US, "%.2f", t.criticalBatteryCellMv / 1000f),
                "cooldownS_告警重复" to (t.cooldownMs / 1000L).toString(),
                "repeatCount_告警重复" to t.alertRepeatCount.toString(),
                "cooldownS_严重低电量重复" to (t.criticalCooldownMs / 1000L).toString(),
                "repeatCount_严重低电量重复" to t.criticalRepeatCount.toString()
            )
            for (f in fields) {
                val v = map[f.key] ?: continue
                f.edit.setText(v)
                f.edit.error = null
            }
            generalRepeat.modeSpinner.setSelection(if (t.alertRepeatMode == AlertRepeatMode.SINGLE) 1 else 0, false)
            criticalRepeat.modeSpinner.setSelection(if (t.criticalRepeatMode == AlertRepeatMode.SINGLE) 1 else 0, false)
            updateRepeatVisibility(generalRepeat)
            updateRepeatVisibility(criticalRepeat)
        }


        val dialog = AlertDialog.Builder(ctx)
            .setTitle("语音告警阈值")
            .setView(scroll)
            .setPositiveButton("保存", null)
            .setNegativeButton("取消", null)
            .setNeutralButton("恢复默认", null)
            .create()

        dialog.setOnShowListener {
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                parse(fields, generalRepeat, criticalRepeat)?.let { parsed ->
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

    private fun parse(
        fields: List<Field>,
        generalRepeat: RepeatUi,
        criticalRepeat: RepeatUi
    ): AlertThresholds? {
        fun Field.intIn(label: String, min: Int, max: Int): Int? {
            val v = edit.text.toString().trim().toIntOrNull()
            if (v == null || v < min || v > max) {
                edit.error = "请输入 $min–$max 的整数"
                edit.requestFocus()
                return null
            }
            return v
        }

        fun RepeatUi.mode(): AlertRepeatMode =
            if (modeSpinner.selectedItemPosition == 1) AlertRepeatMode.SINGLE else AlertRepeatMode.CONTINUOUS

        fun Field.volts(): Int? {
            val v = edit.text.toString().trim().replace(',', '.').toDoubleOrNull()
            if (v == null || v < 2.5 || v > 4.5) {
                edit.error = "请输入 2.5–4.5 的电压"
                edit.requestFocus()
                return null
            }
            return (v * 1000.0).roundToInt()
        }

        val lowLq = fields.first { it.key == "lowLq" }.intIn("低 LQ", 1, 100) ?: return null
        val lowRssi = fields.first { it.key == "lowRssi" }.intIn("低 RSSI", 1, 255) ?: return null
        val lowCellMv = fields.first { it.key == "lowBatteryCellV" }.volts() ?: return null
        val critCellMv = fields.first { it.key == "criticalBatteryCellV" }.volts() ?: return null
        if (critCellMv > lowCellMv) {
            fields.first { it.key == "criticalBatteryCellV" }.edit.error = "严重电压阈值不应高于低电量阈值"
            return null
        }

        val generalMode = generalRepeat.mode()
        val criticalMode = criticalRepeat.mode()
        // Only validate the field belonging to the selected mode; keep a valid
        // hidden value if there is one, otherwise fall back to its default.
        fun activeValue(field: Field, active: Boolean, label: String, min: Int, max: Int, fallback: Int): Int? {
            if (active) return field.intIn(label, min, max)
            val v = field.edit.text.toString().trim().toIntOrNull()
            return if (v != null && v in min..max) v else fallback
        }
        val generalInterval = activeValue(
            generalRepeat.intervalField, generalMode == AlertRepeatMode.CONTINUOUS,
            "告警播报间隔", 1, 120, 10
        ) ?: return null
        val generalCount = activeValue(
            generalRepeat.countField, generalMode == AlertRepeatMode.SINGLE,
            "告警单次次数", 1, AlertIds.MAX_REPEAT_COUNT, 1
        ) ?: return null
        val criticalInterval = activeValue(
            criticalRepeat.intervalField, criticalMode == AlertRepeatMode.CONTINUOUS,
            "严重告警播报间隔", 1, 120, 15
        ) ?: return null
        val criticalCount = activeValue(
            criticalRepeat.countField, criticalMode == AlertRepeatMode.SINGLE,
            "严重告警单次次数", 1, AlertIds.MAX_REPEAT_COUNT, 1
        ) ?: return null

        return AlertThresholds(
            lowLq = lowLq,
            lowRssi = lowRssi,
            lowBatteryCellMv = lowCellMv,
            criticalBatteryCellMv = critCellMv,
            alertRepeatMode = generalMode,
            cooldownMs = generalInterval * 1000L,
            alertRepeatCount = generalCount,
            criticalRepeatMode = criticalMode,
            criticalCooldownMs = criticalInterval * 1000L,
            criticalRepeatCount = criticalCount
        )
    }
}
