package com.elrshelper.remote.ui

import android.app.AlertDialog
import android.content.Context
import android.graphics.Color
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
        val bg: String
        val border: String
        val fg: String
        when (tone) {
            Tone.NEUTRAL -> {
                bg = "#FF0C0C10"; border = "#FF34343E"; fg = "#FFA6A6B2"
            }
            Tone.OK -> {
                bg = "#FF0A140D"; border = "#8050DC78"; fg = "#FF6EE696"
            }
            Tone.WARN -> {
                bg = "#FF1A1004"; border = "#80FFB020"; fg = "#FFFFC04A"
            }
            Tone.DANGER -> {
                bg = "#FF1E080A"; border = "#B0FF2430"; fg = "#FFFF5A62"
            }
            Tone.ACCENT -> {
                bg = "#FF1A0C06"; border = "#B0FF601C"; fg = "#FFFF7A3A"
            }
            Tone.INFO -> {
                bg = "#FF0C0C10"; border = "#804E4E5A"; fg = "#FFEEEEF2"
            }
        }
        tv.text = text
        tv.setTextColor(Color.parseColor(fg))
        tv.background = GradientDrawable().apply {
            cornerRadius = Ui.dp(ctx, 2f).toFloat()
            setColor(Color.parseColor(bg))
            setStroke(Ui.dp(ctx, 1f), Color.parseColor(border))
        }
    }

    /** Label + value pair used inside metric cells built programmatically. */
    fun metricCell(ctx: Context, label: String, value: String, valueSizeSp: Float = 15f, valueColor: Int = Color.parseColor("#FFFFFFFF")): LinearLayout {
        val cell = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        cell.addView(TextView(ctx).apply {
            text = label
            textSize = 11f
            setTextColor(Color.parseColor("#FFA6A6B2"))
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
