package com.elrshelper.remote.ui

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Rect
import android.util.AttributeSet
import android.view.View

import com.elrshelper.remote.R

/**
 * Brand title that scales its font so the text ink spans the full available row
 * width, matching the full-width ELRS HELPER heading on the web OTA page. The
 * view height follows the resulting glyph height, so it stays compact on any
 * screen width.
 */
class FullWidthTitleView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null
) : View(context, attrs) {

    private val label = "ELRS HELPER"
    private val bounds = Rect()
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = context.getColor(R.color.accent)
        typeface = context.resources.getFont(R.font.rog)
        letterSpacing = 0f
    }

    init {
        contentDescription = label
    }

    private fun fitText(availableWidth: Float) {
        if (availableWidth <= 0f || label.isEmpty()) {
            bounds.setEmpty()
            return
        }
        paint.textSize = 100f
        paint.getTextBounds(label, 0, label.length, bounds)
        val baseWidth = bounds.width().coerceAtLeast(1)
        paint.textSize = 100f * availableWidth / baseWidth
        paint.getTextBounds(label, 0, label.length, bounds)
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val width = getDefaultSize(suggestedMinimumWidth, widthMeasureSpec)
        fitText((width - paddingLeft - paddingRight).toFloat())
        val desiredHeight = bounds.height() + paddingTop + paddingBottom
        setMeasuredDimension(width, resolveSize(desiredHeight, heightMeasureSpec))
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val available = width - paddingLeft - paddingRight
        if (available <= 0 || label.isEmpty()) return
        fitText(available.toFloat())
        val contentHeight = height - paddingTop - paddingBottom
        val baseline = paddingTop + (contentHeight - bounds.height()) / 2f - bounds.top
        canvas.drawText(label, paddingLeft - bounds.left.toFloat(), baseline, paint)
    }
}
