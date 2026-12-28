package com.elrshelper.remote.ui

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import android.util.AttributeSet
import android.util.TypedValue
import android.view.MotionEvent
import android.view.ViewConfiguration
import android.view.View

import com.elrshelper.remote.R
import com.elrshelper.remote.alert.FcModeRange
import kotlin.math.abs

/**
 * Betaflight/INAV Configurator style AUX range slider.
 *
 * Mirrors the Modes/Auxiliary tab range widget: 900..2100 us track, highlighted
 * active range between two handles, 200 us pips and a live channel marker.
 * Both handles and the orange segment can be dragged with a 25 us snap grid and
 * a 25 us minimum width, matching the BF/INAV Configurator range editor.
 */
class ModeRangeBarView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null
) : View(context, attrs) {

    interface OnRangeChangeListener {
        /** [finished] is true when the drag gesture ends and the range should be committed. */
        fun onRangeChanged(startUs: Int, endUs: Int, finished: Boolean)
    }

    var onRangeChangeListener: OnRangeChangeListener? = null

    private var startUs = 1300
    private var endUs = 1700
    private var channelUs: Int? = null

    private enum class DragPart { START, END, WHOLE }

    private var activeDrag: DragPart? = null
    private var dragDownX = 0f
    private var dragDownY = 0f
    private var dragOriginStartUs = 0
    private var dragOriginEndUs = 0
    private var dragDirty = false
    private val touchSlop = ViewConfiguration.get(context).scaledTouchSlop

    private val trackPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = context.getColor(R.color.track)
    }
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = context.getColor(R.color.accent)
    }
    private val handleStrokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#FF000000")
        style = Paint.Style.STROKE
        strokeWidth = dp(2f)
    }
    private val markerOutlinePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#FF000000")
    }
    private val markerPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = context.getColor(R.color.accent)
    }
    private val pipPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = context.getColor(R.color.border)
        strokeWidth = dp(1f)
    }
    private val pipLabelPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = context.getColor(R.color.text_muted)
        textSize = sp(9.5f)
        typeface = Typeface.MONOSPACE
        textAlign = Paint.Align.CENTER
    }
    private val rect = RectF()

    init {
        isClickable = true
    }

    fun setRange(startUs: Int, endUs: Int) {
        val normalized = FcModeRange.normalize(startUs, endUs)
        if (normalized.first == this.startUs && normalized.second == this.endUs) return
        this.startUs = normalized.first
        this.endUs = normalized.second
        invalidate()
    }

    /** Live AUX channel position in microseconds; null hides the marker. */
    fun setChannelUs(us: Int?) {
        val clamped = us?.coerceIn(MIN_US, MAX_US)
        if (clamped == channelUs) return
        channelUs = clamped
        invalidate()
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val width = MeasureSpec.getSize(widthMeasureSpec)
        val desiredHeight = paddingTop + paddingBottom + dp(46f).toInt()
        setMeasuredDimension(width, resolveSize(desiredHeight, heightMeasureSpec))
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        val handleRadius = dp(6.5f)
        val left = paddingLeft + handleRadius
        val right = width - paddingRight - handleRadius
        if (right <= left) return false

        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                dragDownX = event.x
                dragDownY = event.y
                dragOriginStartUs = startUs
                dragOriginEndUs = endUs
                dragDirty = false
                activeDrag = null
                return true
            }
            MotionEvent.ACTION_MOVE -> {
                val dx = event.x - dragDownX
                val dy = event.y - dragDownY
                if (activeDrag == null) {
                    // Let a vertical scroll win; only start a range drag on a horizontal gesture.
                    if (abs(dx) <= touchSlop || abs(dx) <= abs(dy)) return true
                    activeDrag = pickDragPart(dragDownX, left, right)
                    parent?.requestDisallowInterceptTouchEvent(true)
                    invalidate()
                }
                val part = activeDrag ?: return true
                val usPerPx = (MAX_US - MIN_US).toFloat() / (right - left)
                val deltaUs = dx * usPerPx
                val range = FcModeRange.drag(
                    part.toRangeHandle(),
                    dragOriginStartUs,
                    dragOriginEndUs,
                    deltaUs
                )
                if (range.first != startUs || range.second != endUs) {
                    startUs = range.first
                    endUs = range.second
                    dragDirty = true
                    invalidate()
                    onRangeChangeListener?.onRangeChanged(startUs, endUs, false)
                }
                return true
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                parent?.requestDisallowInterceptTouchEvent(false)
                val wasDragging = activeDrag != null
                activeDrag = null
                if (wasDragging) {
                    if (dragDirty && event.actionMasked == MotionEvent.ACTION_UP) {
                        onRangeChangeListener?.onRangeChanged(startUs, endUs, true)
                    } else if (dragDirty) {
                        // Treat cancellation as a commit of the last dragged values.
                        onRangeChangeListener?.onRangeChanged(startUs, endUs, true)
                    }
                    dragDirty = false
                    invalidate()
                } else if (event.actionMasked == MotionEvent.ACTION_UP) {
                    performClick()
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

    private fun pickDragPart(x: Float, left: Float, right: Float): DragPart {
        val startX = xForUs(dragOriginStartUs, left, right)
        val endX = xForUs(dragOriginEndUs, left, right)
        val hit = dp(16f)
        val dStart = abs(x - startX)
        val dEnd = abs(x - endX)
        return when {
            dStart <= hit && dEnd <= hit -> if (dStart <= dEnd) DragPart.START else DragPart.END
            dStart <= hit -> DragPart.START
            dEnd <= hit -> DragPart.END
            x > startX && x < endX -> DragPart.WHOLE
            x <= startX -> DragPart.START
            else -> DragPart.END
        }
    }

    private fun DragPart.toRangeHandle(): FcModeRange.Handle = when (this) {
        DragPart.START -> FcModeRange.Handle.START
        DragPart.END -> FcModeRange.Handle.END
        DragPart.WHOLE -> FcModeRange.Handle.WHOLE
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val handleRadius = dp(6.5f)
        val trackHeight = dp(7f)
        val left = paddingLeft + handleRadius
        val right = width - paddingRight - handleRadius
        if (right <= left) return
        val centerY = paddingTop + dp(12f)
        val top = centerY - trackHeight / 2f
        val bottom = centerY + trackHeight / 2f
        val radius = trackHeight / 2f

        rect.set(left, top, right, bottom)
        canvas.drawRoundRect(rect, radius, radius, trackPaint)

        val startX = xForUs(startUs, left, right)
        val endX = xForUs(endUs, left, right)
        if (endX > startX) {
            rect.set(startX, top, endX, bottom)
            canvas.drawRoundRect(rect, radius, radius, fillPaint)
        }

        val wholeActive = activeDrag == DragPart.WHOLE
        drawHandle(canvas, startX, centerY, handleRadius, wholeActive || activeDrag == DragPart.START)
        drawHandle(canvas, endX, centerY, handleRadius, wholeActive || activeDrag == DragPart.END)

        // Current channel marker, drawn above the handles like BF/INAV's slider marker.
        channelUs?.let { us ->
            val x = xForUs(us, left, right)
            val markerTop = paddingTop + dp(1f)
            val markerBottom = paddingTop + dp(27f)
            rect.set(x - dp(3f), markerTop, x + dp(3f), markerBottom)
            canvas.drawRoundRect(rect, dp(2f), dp(2f), markerOutlinePaint)
            rect.set(x - dp(1.5f), markerTop + dp(1f), x + dp(1.5f), markerBottom - dp(1f))
            canvas.drawRoundRect(rect, dp(1.5f), dp(1.5f), markerPaint)
        }

        // BF mobile pip values: 1000..2000 us every 200 us.
        val tickTop = paddingTop + dp(30f)
        val tickBottom = paddingTop + dp(33f)
        val baseline = paddingTop + dp(43f)
        for (v in PIP_VALUES) {
            val x = xForUs(v, left, right)
            canvas.drawLine(x, tickTop, x, tickBottom, pipPaint)
            canvas.drawText(v.toString(), x, baseline, pipLabelPaint)
        }
    }

    private fun drawHandle(canvas: Canvas, x: Float, centerY: Float, radius: Float, active: Boolean) {
        val r = if (active) radius + dp(1.2f) else radius
        canvas.drawCircle(x, centerY, r, fillPaint)
        canvas.drawCircle(x, centerY, r, handleStrokePaint)
    }

    private fun xForUs(us: Int, left: Float, right: Float): Float {
        val frac = ((us - MIN_US).toFloat() / (MAX_US - MIN_US)).coerceIn(0f, 1f)
        return left + (right - left) * frac
    }

    private fun dp(v: Float): Float = v * resources.displayMetrics.density

    private fun sp(v: Float): Float = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, v, resources.displayMetrics)

    companion object {
        const val MIN_US = FcModeRange.MIN_US
        const val MAX_US = FcModeRange.MAX_US
        private val PIP_VALUES = intArrayOf(1000, 1200, 1400, 1600, 1800, 2000)
    }
}
