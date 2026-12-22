package com.elrshelper.remote.ui

import android.app.Dialog
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import com.elrshelper.remote.protocol.ThemeInfo
import kotlin.math.abs
import kotlin.math.pow

/**
 * Colours and style taken from the module's active theme editor theme.
 * The pairing and confirmation dialogs use the same palette and classic/ELRS
 * styling as the helper screen, including custom themes exported from the web
 * editor.
 */
data class ModuleTheme(
    val bg: Int,
    val panel: Int,
    val accent: Int,
    val alert: Int,
    val text: Int,
    val textDim: Int,
    val uiStyle: Int = 0,
    val animSpeed: Int = 100,
    val animCurve: Int = 0
) {
    companion object {
        val DEFAULT = ModuleTheme(
            bg = Color.parseColor("#FF0C0C10"),
            panel = Color.parseColor("#FF1A1A20"),
            accent = Color.parseColor("#FFFF601C"),
            alert = Color.parseColor("#FFFF2430"),
            text = Color.parseColor("#FFEEEEF2"),
            textDim = Color.parseColor("#FF80808C"),
            uiStyle = 0,
            animSpeed = 100,
            animCurve = 0
        )

        fun fromInfo(info: ThemeInfo): ModuleTheme = ModuleTheme(
            bg = info.bg,
            panel = info.panel,
            accent = info.accent,
            alert = info.alert,
            text = info.text,
            textDim = info.textDim,
            uiStyle = info.uiStyle.coerceIn(0, 1),
            animSpeed = info.animSpeed.coerceIn(25, 250),
            animCurve = info.animCurve.coerceIn(0, 4)
        )
    }
}

/**
 * Static modal dialog drawn entirely by [RippleChoiceView]: title, message,
 * optional hero code, stacked choice boxes with a static accent preselection
 * highlight, and an optional secondary action. App-side dialogs are
 * intentionally animation-free; the module screen keeps the themed motion.
 */
class RippleChoiceDialog(
    context: Context,
    theme: ModuleTheme,
    val spec: Spec,
    private val onChoice: (Int) -> Unit,
    private val onExtra: (() -> Unit)? = null
) {
    data class Spec(
        val title: String,
        val message: String,
        val code: String? = null,
        val choices: List<String>,
        val defaultChoice: Int = 0,
        val filledChoice: Int = defaultChoice,
        val destructiveChoice: Int? = null,
        val extraAction: String? = null,
        val backChoice: Int? = null
    )

    private val dialog = Dialog(context)
    private val view = RippleChoiceView(context, theme, spec) { index ->
        if (dialog.isShowing) onChoice(index)
    }

    init {
        view.onExtraAction = {
            if (dialog.isShowing) onExtra?.invoke()
        }
        dialog.requestWindowFeature(android.view.Window.FEATURE_NO_TITLE)
        dialog.setContentView(view)
        dialog.setCancelable(false)
        dialog.setCanceledOnTouchOutside(false)
        dialog.window?.let { w ->
            w.setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            w.setWindowAnimations(0)
            w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
            w.setDimAmount(0.78f)
        }
        dialog.setOnKeyListener { _, keyCode, event ->
            if (keyCode == KeyEvent.KEYCODE_BACK && event.action == KeyEvent.ACTION_UP) {
                val back = spec.backChoice
                if (back != null) view.choose(back)
                true
            } else {
                keyCode == KeyEvent.KEYCODE_BACK
            }
        }
    }

    fun show() {
        if (dialog.isShowing) return
        dialog.show()
        dialog.window?.setLayout(
            WindowManager.LayoutParams.MATCH_PARENT,
            WindowManager.LayoutParams.MATCH_PARENT
        )
    }

    fun dismiss() {
        if (dialog.isShowing) dialog.dismiss()
    }

    fun isShowing(): Boolean = dialog.isShowing

    fun updateTheme(theme: ModuleTheme) {
        view.setTheme(theme)
    }
}

@Suppress("ClickableViewAccessibility")
private class RippleChoiceView(
    context: Context,
    theme: ModuleTheme,
    private val spec: RippleChoiceDialog.Spec,
    private val onChoice: (Int) -> Unit
) : View(context) {

    var onExtraAction: (() -> Unit)? = null

    private var palette: ModuleTheme = theme
    private val density = resources.displayMetrics.density
    private val scaledDensity = resources.displayMetrics.scaledDensity
    private val cardRect = RectF()
    private val choiceRects = ArrayList<RectF>()
    private val extraRect = RectF()
    private var messageLines: List<String> = emptyList()
    private var titleTop = 0f
    private var messageTop = 0f
    private var codeTop = 0f
    private var extraTop = 0f
    private var layoutWidth = 0
    private var layoutHeight = 0

    private val titlePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.DEFAULT_BOLD
        textSize = 17f * scaledDensity
    }
    private val bodyPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = 13.5f * scaledDensity
    }
    private val codePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
        textSize = 33f * scaledDensity
        textAlign = Paint.Align.CENTER
    }
    private val choicePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.DEFAULT_BOLD
        textSize = 15f * scaledDensity
        textAlign = Paint.Align.CENTER
    }
    private val extraPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.DEFAULT_BOLD
        textSize = 13f * scaledDensity
        textAlign = Paint.Align.CENTER
    }
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = dp(1f)
    }
    private val dividerPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        strokeWidth = dp(1f)
    }
    private val clipPath = Path()


    init {
        setBackgroundColor(Color.TRANSPARENT)
        contentDescription = buildString {
            append(spec.title).append(' ').append(spec.message)
            spec.code?.let { append(" ").append(it) }
            append(" ").append(spec.choices.joinToString(" "))
        }
        applyTheme()
    }

    fun setTheme(theme: ModuleTheme) {
        palette = theme
        applyTheme()
        requestLayout()
        invalidate()
    }

    private fun applyTheme() {
        titlePaint.color = palette.text
        bodyPaint.color = palette.textDim
        codePaint.color = palette.accent
        extraPaint.color = palette.alert
    }

    private fun dp(value: Float): Float = value * density

    private fun withAlpha(color: Int, alpha: Int): Int =
        (color and 0x00FFFFFF) or (alpha.coerceIn(0, 255) shl 24)

    private fun luminance(color: Int): Double {
        fun channel(v: Int): Double {
            val c = v / 255.0
            return if (c <= 0.03928) c / 12.92 else ((c + 0.055) / 1.055).pow(2.4)
        }
        return 0.2126 * channel((color shr 16) and 0xFF) +
            0.7152 * channel((color shr 8) and 0xFF) +
            0.0722 * channel(color and 0xFF)
    }

    private fun readableOn(color: Int): Int =
        if (luminance(color) > 0.35) Color.BLACK else Color.WHITE

    private fun contrastInk(background: Int): Int {
        val lb = luminance(background)
        val lt = abs(luminance(palette.text) - lb)
        val lg = abs(luminance(palette.bg) - lb)
        return if (lt >= lg) palette.text else palette.bg
    }

    private fun wrapLines(text: String, paint: Paint, maxWidth: Float): List<String> {
        val out = ArrayList<String>()
        for (para in text.split('\n')) {
            if (para.isEmpty()) {
                out.add("")
                continue
            }
            var start = 0
            while (start < para.length) {
                val count = paint.breakText(para, start, para.length, true, maxWidth, null)
                val n = if (count <= 0) 1 else count
                out.add(para.substring(start, start + n))
                start += n
            }
        }
        return out
    }

    private fun buildLayout() {
        val w = width.toFloat()
        val h = height.toFloat()
        if (w <= 0f || h <= 0f) return
        if (layoutWidth == width && layoutHeight == height && choiceRects.isNotEmpty()) return
        layoutWidth = width
        layoutHeight = height
        val pad = dp(20f)
        val cardW = minOf(w - dp(28f), dp(332f)).coerceAtLeast(dp(220f))
        messageLines = wrapLines(spec.message, bodyPaint, cardW - pad * 2f)
        val fmBody = bodyPaint.fontMetrics
        val lineH = fmBody.descent - fmBody.ascent
        val headerH = if (palette.uiStyle == 1) dp(38f) else 0f
        val titleH = if (palette.uiStyle == 1) 0f else
            (titlePaint.fontMetrics.descent - titlePaint.fontMetrics.ascent)
        var height = headerH + dp(14f)
        if (titleH > 0f) height += titleH + dp(8f)
        height += messageLines.size * lineH
        if (spec.code != null) {
            val fmCode = codePaint.fontMetrics
            height += dp(8f) + (fmCode.descent - fmCode.ascent)
        }
        val choiceH = dp(46f)
        val choiceGap = dp(8f)
        height += dp(12f) + spec.choices.size * choiceH +
            (spec.choices.size - 1).coerceAtLeast(0) * choiceGap
        val extraH = if (spec.extraAction != null) dp(40f) else 0f
        if (extraH > 0f) height += dp(4f) + extraH
        height += dp(16f)
        val cardH = minOf(height, h - dp(20f))
        val left = (w - cardW) / 2f
        val top = (h - cardH) / 2f
        cardRect.set(left, top, left + cardW, top + cardH)

        var y = top + headerH + dp(14f)
        if (titleH > 0f) {
            titleTop = y
            y += titleH + dp(8f)
        } else {
            titleTop = top + (headerH - (titlePaint.fontMetrics.descent -
                titlePaint.fontMetrics.ascent)) / 2f
        }
        messageTop = y
        y += messageLines.size * lineH
        if (spec.code != null) {
            codeTop = y + dp(8f)
            y = codeTop + (codePaint.fontMetrics.descent - codePaint.fontMetrics.ascent)
        }
        choiceRects.clear()
        var cy = y + dp(12f)
        for (i in spec.choices.indices) {
            choiceRects.add(
                RectF(
                    left + pad,
                    cy,
                    left + cardW - pad,
                    cy + choiceH
                )
            )
            cy += choiceH + choiceGap
        }
        if (spec.extraAction != null) {
            extraTop = cy - choiceGap + dp(4f)
            extraRect.set(left + pad, extraTop, left + cardW - pad, extraTop + extraH)
        } else {
            extraRect.setEmpty()
        }
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        if (width <= 0 || height <= 0) return
        buildLayout()
        if (cardRect.isEmpty) return
        val radius = dp(7f)
        clipPath.reset()
        clipPath.addRoundRect(cardRect, radius, radius, Path.Direction.CW)

        canvas.save()
        canvas.clipPath(clipPath)
        fillPaint.color = palette.bg
        canvas.drawRect(cardRect, fillPaint)

        if (palette.uiStyle == 1) {
            val headerBottom = cardRect.top + dp(38f)
            fillPaint.color = palette.panel
            canvas.drawRect(cardRect.left, cardRect.top, cardRect.right, headerBottom, fillPaint)
            fillPaint.color = withAlpha(palette.accent, 150)
            canvas.drawRect(cardRect.left, headerBottom - dp(2f), cardRect.right, headerBottom, fillPaint)
        }
        canvas.restore()

        // Card outline.
        strokePaint.color = withAlpha(palette.textDim, 170)
        canvas.drawRoundRect(cardRect, radius, radius, strokePaint)

        // Title.
        val pad = dp(20f)
        val titleFm = titlePaint.fontMetrics
        if (palette.uiStyle == 1) {
            titlePaint.color = contrastInk(palette.panel)
            val baseline = cardRect.top + (dp(38f) - (titleFm.descent - titleFm.ascent)) / 2f -
                titleFm.ascent
            canvas.drawText(spec.title, cardRect.left + pad, baseline, titlePaint)
        } else {
            titlePaint.color = palette.text
            fillPaint.color = palette.accent
            canvas.drawRect(
                cardRect.left + pad,
                titleTop + dp(3f),
                cardRect.left + pad + dp(4f),
                titleTop + (titleFm.descent - titleFm.ascent) - dp(2f),
                fillPaint
            )
            val baseline = titleTop - titleFm.ascent
            canvas.drawText(spec.title, cardRect.left + pad + dp(10f), baseline, titlePaint)
        }

        // Body message.
        bodyPaint.color = palette.textDim
        val bodyFm = bodyPaint.fontMetrics
        val lineH = bodyFm.descent - bodyFm.ascent
        var lineY = messageTop
        for (line in messageLines) {
            canvas.drawText(line, cardRect.left + pad, lineY - bodyFm.ascent, bodyPaint)
            lineY += lineH
        }

        // Hero pairing code.
        if (spec.code != null) {
            codePaint.color = palette.accent
            val baseline = codeTop - codePaint.fontMetrics.ascent
            canvas.drawText(spec.code, cardRect.centerX(), baseline, codePaint)
        }

        // Choice boxes: the configured primary choice is accent-filled, the
        // others are unfilled outlines; destructive choices use alert text.
        val boxRadius = dp(4f)
        strokePaint.color = withAlpha(palette.textDim, 150)
        for (i in choiceRects.indices) {
            val rect = choiceRects[i]
            if (i == spec.filledChoice) {
                fillPaint.color = palette.accent
                canvas.drawRoundRect(rect, boxRadius, boxRadius, fillPaint)
            }
            canvas.drawRoundRect(rect, boxRadius, boxRadius, strokePaint)
        }
        if (choiceRects.isNotEmpty()) {
            val choiceFm = choicePaint.fontMetrics
            for (i in choiceRects.indices) {
                val rect = choiceRects[i]
                choicePaint.color = when {
                    i == spec.filledChoice -> readableOn(palette.accent)
                    spec.destructiveChoice == i -> palette.alert
                    else -> palette.text
                }
                val baseline = rect.centerY() - (choiceFm.ascent + choiceFm.descent) / 2f
                canvas.drawText(spec.choices[i], rect.centerX(), baseline, choicePaint)
            }
        }

        // Optional secondary action (clear module authorisations).
        if (spec.extraAction != null) {
            dividerPaint.color = withAlpha(palette.textDim, 80)
            val midY = (extraRect.top + extraRect.bottom) / 2f
            canvas.drawLine(
                extraRect.left + dp(20f), extraRect.top,
                extraRect.right - dp(20f), extraRect.top,
                dividerPaint
            )
            extraPaint.color = palette.alert
            val fm = extraPaint.fontMetrics
            val baseline = midY - (fm.ascent + fm.descent) / 2f
            canvas.drawText(spec.extraAction, cardRect.centerX(), baseline, extraPaint)
        }
    }

    fun choose(index: Int) {
        if (index !in spec.choices.indices) return
        onChoice(index)
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> return true
            MotionEvent.ACTION_UP -> {
                performClick()
                val x = event.x
                val y = event.y
                if (spec.extraAction != null && extraRect.contains(x, y)) {
                    onExtraAction?.invoke()
                    return true
                }
                for (i in choiceRects.indices) {
                    if (choiceRects[i].contains(x, y)) {
                        choose(i)
                        return true
                    }
                }
                return true
            }
        }
        return super.onTouchEvent(event)
    }

    override fun performClick(): Boolean {
        super.performClick()
        return true
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        layoutWidth = 0
        layoutHeight = 0
        choiceRects.clear()
    }
}
