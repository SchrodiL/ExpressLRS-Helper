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

        fun addField(
            key: String,
            label: String,
            hintText: String,
            value: String,
            decimal: Boolean,
            signed: Boolean = false
        ): Field {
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
                inputType = when {
                    decimal -> InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
                    signed -> InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_SIGNED
                    else -> InputType.TYPE_CLASS_NUMBER
                }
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
            count: Int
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
                "cooldownS", "持续播报间隔（秒）", "1–120",
                intervalS.toString(), false
            )
            val countField = addField(
                "repeatCount", "单次播报次数", "1–${AlertIds.MAX_REPEAT_COUNT}",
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

        addField("lowLq", "低 LQ 告警阈值（%）", "1–100", current.lowLq.toString(), false)
        addField(
            "lowRssi", "低 RSSI 告警阈值（dBm）", "-255 ~ -1",
            (-current.lowRssi).toString(), false, signed = true
        )
        addField(
            "lowBatteryCellV", "低电量单芯电压（V）", "2.50–4.50",
            String.format(Locale.US, "%.2f", current.lowBatteryCellMv / 1000f), true
        )
        addField(
            "criticalBatteryCellV", "严重低电量单芯电压（V）", "2.50–4.50",
            String.format(Locale.US, "%.2f", current.criticalBatteryCellMv / 1000f), true
        )
        val repeatUi = addRepeatSection(
            "告警重复（全部告警）",
            current.alertRepeatMode,
            (current.cooldownMs / 1000L).toInt(),
            current.alertRepeatCount
        )

        fun fillFields(t: AlertThresholds) {
            val map = mapOf(
                "lowLq" to t.lowLq.toString(),
                "lowRssi" to (-t.lowRssi).toString(),
                "lowBatteryCellV" to String.format(Locale.US, "%.2f", t.lowBatteryCellMv / 1000f),
                "criticalBatteryCellV" to String.format(Locale.US, "%.2f", t.criticalBatteryCellMv / 1000f),
                "cooldownS" to (t.cooldownMs / 1000L).toString(),
                "repeatCount" to t.alertRepeatCount.toString()
            )
            for (f in fields) {
                val v = map[f.key] ?: continue
                f.edit.setText(v)
                f.edit.error = null
            }
            repeatUi.modeSpinner.setSelection(if (t.alertRepeatMode == AlertRepeatMode.SINGLE) 1 else 0, false)
            updateRepeatVisibility(repeatUi)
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
                parse(fields, repeatUi)?.let { parsed ->
                    onSave(parsed)
                    dialog.dismiss()
                }
            }
            dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener {
                fillFields(AlertThresholds())
                Toast.makeText(ctx, "已填入默认值", Toast.LENGTH_SHORT).show()
            }
        }
        dialog.show()
        Ui.styleDialogButtons(dialog)
        dialog.window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
    }

    private fun parse(
        fields: List<Field>,
        repeatUi: RepeatUi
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
        val rssiField = fields.first { it.key == "lowRssi" }
        val lowRssiDbm = rssiField.edit.text.toString().trim().toIntOrNull()
        if (lowRssiDbm == null || lowRssiDbm !in -255..-1) {
            rssiField.edit.error = "请输入 -255 ~ -1 的整数（dBm）"
            rssiField.edit.requestFocus()
            return null
        }
        val lowRssi = -lowRssiDbm
        val lowCellMv = fields.first { it.key == "lowBatteryCellV" }.volts() ?: return null
        val critCellMv = fields.first { it.key == "criticalBatteryCellV" }.volts() ?: return null
        if (critCellMv > lowCellMv) {
            fields.first { it.key == "criticalBatteryCellV" }.edit.error = "严重阈值不能高于低电量阈值"
            return null
        }

        val repeatMode = repeatUi.mode()
        // Only validate the field belonging to the selected mode; keep a valid
        // hidden value if there is one, otherwise fall back to its default.
        fun activeValue(field: Field, active: Boolean, label: String, min: Int, max: Int, fallback: Int): Int? {
            if (active) return field.intIn(label, min, max)
            val v = field.edit.text.toString().trim().toIntOrNull()
            return if (v != null && v in min..max) v else fallback
        }
        val interval = activeValue(
            repeatUi.intervalField, repeatMode == AlertRepeatMode.CONTINUOUS,
            "告警播报间隔", 1, 120, 10
        ) ?: return null
        val count = activeValue(
            repeatUi.countField, repeatMode == AlertRepeatMode.SINGLE,
            "告警单次次数", 1, AlertIds.MAX_REPEAT_COUNT, 1
        ) ?: return null

        return AlertThresholds(
            lowLq = lowLq,
            lowRssi = lowRssi,
            lowBatteryCellMv = lowCellMv,
            criticalBatteryCellMv = critCellMv,
            alertRepeatMode = repeatMode,
            cooldownMs = interval * 1000L,
            alertRepeatCount = count
        )
    }
}
