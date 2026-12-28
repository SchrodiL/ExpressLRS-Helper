package com.elrshelper.remote.ui

import android.app.AlertDialog
import android.content.Context
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.ViewGroup
import android.widget.Button
import android.widget.LinearLayout
import android.widget.TextView
import com.elrshelper.remote.R

/** Small UI helpers shared by the Activity, chips, parameter rows and dialogs. */
object Ui {

    enum class Tone { NEUTRAL, OK, WARN, DANGER, ACCENT, INFO }

    fun dp(context: Context, value: Float): Int =
        (value * context.resources.displayMetrics.density + 0.5f).toInt()

    /** Style a chip-like TextView with a tinted rounded background. */
    fun applyChip(tv: TextView, text: CharSequence, tone: Tone) {
        val ctx = tv.context
        val bgRes: Int
        val borderRes: Int
        val fgRes: Int
        when (tone) {
            Tone.NEUTRAL -> {
                bgRes = R.color.tone_neutral_bg
                borderRes = R.color.tone_neutral_border
                fgRes = R.color.tone_neutral_fg
            }
            Tone.OK -> {
                bgRes = R.color.tone_ok_bg
                borderRes = R.color.tone_ok_border
                fgRes = R.color.tone_ok_fg
            }
            Tone.WARN -> {
                bgRes = R.color.tone_warn_bg
                borderRes = R.color.tone_warn_border
                fgRes = R.color.tone_warn_fg
            }
            Tone.DANGER -> {
                bgRes = R.color.tone_danger_bg
                borderRes = R.color.tone_danger_border
                fgRes = R.color.tone_danger_fg
            }
            Tone.ACCENT -> {
                bgRes = R.color.tone_accent_bg
                borderRes = R.color.tone_accent_border
                fgRes = R.color.tone_accent_fg
            }
            Tone.INFO -> {
                bgRes = R.color.tone_info_bg
                borderRes = R.color.tone_info_border
                fgRes = R.color.tone_info_fg
            }
        }
        tv.text = text
        tv.setTextColor(ctx.getColor(fgRes))
        tv.background = GradientDrawable().apply {
            cornerRadius = Ui.dp(ctx, 2f).toFloat()
            setColor(ctx.getColor(bgRes))
            setStroke(Ui.dp(ctx, 1f), ctx.getColor(borderRes))
        }
    }

    /** Label + value pair used inside metric cells built programmatically. */
    fun metricCell(ctx: Context, label: String, value: String, valueSizeSp: Float = 15f, valueColor: Int? = null): LinearLayout {
        val cell = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        cell.addView(TextView(ctx).apply {
            text = label
            textSize = 11f
            setTextColor(ctx.getColor(R.color.text_secondary))
        })
        cell.addView(TextView(ctx).apply {
            text = value
            textSize = valueSizeSp
            typeface = Typeface.MONOSPACE
            setTextColor(valueColor ?: ctx.getColor(R.color.text_value))
            gravity = Gravity.START
        })
        return cell
    }

    /** Style an AlertDialog action button with the same thin orange frame as app buttons. */
    fun styleDialogButton(button: Button) {
        val ctx = button.context
        button.setBackgroundResource(R.drawable.bg_button_ghost)
        button.setTextColor(ctx.getColorStateList(R.color.btn_ghost_text))
        button.textSize = 13f
        button.isAllCaps = false
        button.typeface = Typeface.DEFAULT_BOLD
        button.letterSpacing = 0.04f
        button.minHeight = dp(ctx, 36f)
        button.minimumHeight = dp(ctx, 36f)
        button.minWidth = 0
        button.minimumWidth = 0
        button.setPadding(dp(ctx, 12f), 0, dp(ctx, 12f), 0)
        button.stateListAnimator = null
    }

    /** Apply [styleDialogButton] to every action button on a shown dialog. */
    fun styleDialogButtons(dialog: AlertDialog) {
        for (which in intArrayOf(
            AlertDialog.BUTTON_POSITIVE,
            AlertDialog.BUTTON_NEGATIVE,
            AlertDialog.BUTTON_NEUTRAL
        )) {
            val button = dialog.getButton(which)
            if (button != null) styleDialogButton(button)
        }
        val negative = dialog.getButton(AlertDialog.BUTTON_NEGATIVE) ?: return
        val lp = negative.layoutParams
        if (lp is ViewGroup.MarginLayoutParams) {
            val gap = dp(negative.context, 8f)
            if (lp.marginEnd != gap) {
                lp.marginEnd = gap
                negative.layoutParams = lp
            }
        }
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
