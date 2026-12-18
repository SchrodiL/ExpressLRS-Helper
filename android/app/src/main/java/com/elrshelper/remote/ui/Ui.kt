package com.elrshelper.remote.ui

import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.widget.LinearLayout
import android.widget.TextView

/** Small UI helpers shared by the Activity, chips, parameter rows and dialogs. */
object Ui {

    enum class Tone { NEUTRAL, OK, WARN, DANGER, ACCENT, INFO }

    fun dp(context: Context, value: Float): Int =
        (value * context.resources.displayMetrics.density + 0.5f).toInt()

    /** Style a chip-like TextView with a tinted rounded background. */
    fun applyChip(tv: TextView, text: CharSequence, tone: Tone) {
        val ctx = tv.context
        val bg: String
        val border: String
        val fg: String
        when (tone) {
            Tone.NEUTRAL -> {
                bg = "#FF172433"; border = "#FF26384C"; fg = "#FF9EB1C5"
            }
            Tone.OK -> {
                bg = "#1F43D68B"; border = "#5543D68B"; fg = "#FF5CE3A2"
            }
            Tone.WARN -> {
                bg = "#22FFC857"; border = "#66FFC857"; fg = "#FFFFD166"
            }
            Tone.DANGER -> {
                bg = "#26FF6262"; border = "#80FF6262"; fg = "#FFFF7B7B"
            }
            Tone.ACCENT -> {
                bg = "#26FFA630"; border = "#80FFA630"; fg = "#FFFFB54D"
            }
            Tone.INFO -> {
                bg = "#223CC8C0"; border = "#663CC8C0"; fg = "#FF63DCD5"
            }
        }
        tv.text = text
        tv.setTextColor(Color.parseColor(fg))
        tv.background = GradientDrawable().apply {
            cornerRadius = Ui.dp(ctx, 8f).toFloat()
            setColor(Color.parseColor(bg))
            setStroke(Ui.dp(ctx, 1f), Color.parseColor(border))
        }
    }

    /** Label + value pair used inside metric cells built programmatically. */
    fun metricCell(ctx: Context, label: String, value: String, valueSizeSp: Float = 15f, valueColor: Int = Color.parseColor("#FFF5F9FD")): LinearLayout {
        val cell = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        cell.addView(TextView(ctx).apply {
            text = label
            textSize = 11f
            setTextColor(Color.parseColor("#FF9EB1C5"))
        })
        cell.addView(TextView(ctx).apply {
            text = value
            textSize = valueSizeSp
            typeface = Typeface.MONOSPACE
            setTextColor(valueColor)
            gravity = Gravity.START
        })
        return cell
    }

    /** Category color for a parameter type badge. */
    fun paramTypeLabel(typeName: String?): String = when (typeName) {
        "FOLDER", "DEVICE", "DEVICE_FOLDER" -> "文件夹"
        "INFO" -> "信息"
        "BACK" -> "返回"
        "COMMAND" -> "命令"
        "SELECT" -> "选择"
        "STRING" -> "字符串"
        "FLOAT" -> "浮点"
        "UINT8", "UINT16", "UINT32" -> "整数"
        "INT8", "INT16", "INT32" -> "有符号整数"
        "UINT64", "INT64" -> "64 位整数"
        null -> "未知"
        else -> typeName
    }
}
