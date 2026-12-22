package com.elrshelper.remote.ui

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.util.AttributeSet
import android.view.View
import com.elrshelper.remote.R

/**
 * Ten-segment progress bar matching the module screen's segmented bar.
 * Pass null to show only the unlit track.
 */
class SegmentedBarView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null
) : View(context, attrs) {

    private var progress: Int? = null
    private var fillColor: Int = context.getColor(R.color.accent)

    private val trackPaint = Paint().apply {
        color = context.getColor(R.color.track)
        isAntiAlias = false
    }
    private val fillPaint = Paint().apply { isAntiAlias = false }

    private val segmentGap = dp(3f)
    private val barHeight = dp(10f)

    fun setProgress(value: Int?, color: Int = context.getColor(R.color.accent)) {
        val clamped = value?.coerceIn(0, 100)
        if (clamped == progress && color == fillColor) return
        progress = clamped
        fillColor = color
        invalidate()
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val width = MeasureSpec.getSize(widthMeasureSpec)
        val desired = (paddingTop + paddingBottom + barHeight + 0.5f).toInt()
        setMeasuredDimension(width, resolveSize(desired, heightMeasureSpec))
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val left = paddingLeft.toFloat()
        val right = width - paddingRight.toFloat()
        if (right <= left) return
        val segmentWidth = (right - left - segmentGap * (SEGMENTS - 1)) / SEGMENTS
        if (segmentWidth <= 0f) return
        val top = paddingTop.toFloat()
        val bottom = top + barHeight
        val value = progress
        fillPaint.color = fillColor
        for (i in 0 until SEGMENTS) {
            val x = left + i * (segmentWidth + segmentGap)
            canvas.drawRect(x, top, x + segmentWidth, bottom, trackPaint)
            if (value != null) {
                val lo = i * 100 / SEGMENTS
                val hi = (i + 1) * 100 / SEGMENTS
                if (value >= hi) {
                    canvas.drawRect(x, top, x + segmentWidth, bottom, fillPaint)
                } else if (value > lo) {
                    val partial = segmentWidth * (value - lo) / (hi - lo)
                    if (partial > 0f) canvas.drawRect(x, top, x + partial, bottom, fillPaint)
                }
            }
        }
    }

    private fun dp(v: Float): Float = v * resources.displayMetrics.density

    companion object {
        private const val SEGMENTS = 10
    }
}
