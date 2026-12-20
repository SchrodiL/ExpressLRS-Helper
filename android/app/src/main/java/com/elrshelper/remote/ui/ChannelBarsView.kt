package com.elrshelper.remote.ui

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import android.util.AttributeSet
import android.util.TypedValue
import android.view.View

import com.elrshelper.remote.R

/**
 * Lightweight custom view drawing 16 CRSF channel bars (2 columns x 8 rows).
 * Channel raw values are 172..1811; null means invalid/stale -> "--".
 */
class ChannelBarsView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null
) : View(context, attrs) {

    private val rows = 8
    private val columns = 2
    private val channelValues = IntArray(16)
    private var valid = false

    private val labelPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#FF9EB1C5")
        textSize = sp(10f)
        typeface = Typeface.MONOSPACE
    }
    private val valuePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#FFEBF2F9")
        textSize = sp(10f)
        typeface = Typeface.MONOSPACE
        textAlign = Paint.Align.RIGHT
    }
    private val invalidPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#FF6C8095")
        textSize = sp(10f)
        typeface = Typeface.MONOSPACE
        textAlign = Paint.Align.RIGHT
    }
    private val trackPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#FF1B2A3A")
    }
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = context.getColor(R.color.accent)
    }
    private val rect = RectF()

    private val rowHeight = dp(23f)
    private val barHeight = dp(6f)
    private val labelWidth = dp(31f)
    private val valueWidth = dp(38f)
    private val columnGap = dp(10f)

    fun setChannels(values: List<Int>?) {
        valid = values != null && values.size >= 16
        if (valid) {
            for (i in 0 until 16) channelValues[i] = values!![i]
        }
        invalidate()
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val width = MeasureSpec.getSize(widthMeasureSpec)
        val desiredHeight = (paddingTop + paddingBottom + rows * rowHeight).toInt()
        setMeasuredDimension(width, resolveSize(desiredHeight, heightMeasureSpec))
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val availableWidth = width - paddingLeft - paddingRight
        if (availableWidth <= 0) return
        val cellWidth = (availableWidth - columnGap) / columns
        val fm = labelPaint.fontMetrics
        val baselineOffset = (-fm.ascent - fm.descent) / 2f

        for (i in 0 until 16) {
            val col = i / rows
            val row = i % rows
            val cellLeft = paddingLeft + col * (cellWidth + columnGap)
            val centerY = paddingTop + row * rowHeight + rowHeight / 2f

            labelPaint.textAlign = Paint.Align.LEFT
            canvas.drawText("CH${i + 1}", cellLeft, centerY + baselineOffset, labelPaint)

            val barLeft = cellLeft + labelWidth
            val barRight = cellLeft + cellWidth - valueWidth
            rect.set(barLeft, centerY - barHeight / 2f, barRight, centerY + barHeight / 2f)
            canvas.drawRoundRect(rect, barHeight / 2f, barHeight / 2f, trackPaint)

            val valueRight = cellLeft + cellWidth
            if (valid) {
                val value = channelValues[i]
                val frac = ((value - MIN_CHANNEL) / (MAX_CHANNEL - MIN_CHANNEL)).coerceIn(0f, 1f)
                if (frac > 0f && barRight > barLeft) {
                    rect.set(
                        barLeft,
                        centerY - barHeight / 2f,
                        barLeft + (barRight - barLeft) * frac,
                        centerY + barHeight / 2f
                    )
                    canvas.drawRoundRect(rect, barHeight / 2f, barHeight / 2f, fillPaint)
                }
                canvas.drawText(value.toString(), valueRight, centerY + baselineOffset, valuePaint)
            } else {
                canvas.drawText("--", valueRight, centerY + baselineOffset, invalidPaint)
            }
        }
    }

    private fun dp(v: Float): Float = v * resources.displayMetrics.density

    private fun sp(v: Float): Float = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, v, resources.displayMetrics)

    companion object {
        private const val MIN_CHANNEL = 172f
        private const val MAX_CHANNEL = 1811f
    }
}
