package com.yotakon.pes6recomp

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.util.SparseIntArray
import android.view.MotionEvent
import android.view.View
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.min

/**
 * Overlay tactil sobre la superficie SDL. Traduce cada dedo a un boton PSP y
 * publica la mascara combinada en el estado nativo (el mismo que lee sceCtrl).
 *
 * Los dedos que caen fuera de un boton no se consumen: el evento sigue a SDL.
 */
class TouchPadView(context: Context) : View(context) {

    private companion object {
        const val B_SELECT = 0x0001
        const val B_START = 0x0008
        const val B_UP = 0x0010
        const val B_RIGHT = 0x0020
        const val B_DOWN = 0x0040
        const val B_LEFT = 0x0080
        const val B_L = 0x0100
        const val B_R = 0x0200
        const val B_TRIANGLE = 0x1000
        const val B_CIRCLE = 0x2000
        const val B_CROSS = 0x4000
        const val B_SQUARE = 0x8000
    }

    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0x40FFFFFF }
    private val pressedPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0x99FFB74D.toInt() }
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 3f
        color = 0x66FFFFFF
    }
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.WHITE
        textAlign = Paint.Align.CENTER
        typeface = android.graphics.Typeface.DEFAULT_BOLD
    }

    /** pointerId -> boton. */
    private val active = SparseIntArray()
    private val pressed = HashSet<Int>()

    private var width = 0f
    private var height = 0f
    private var dpadCx = 0f
    private var dpadCy = 0f
    private var dpadUnit = 0f
    private var faceCx = 0f
    private var faceCy = 0f
    private var faceRadius = 0f
    private val shoulder = RectF()
    private val shoulderR = RectF()
    private val startRect = RectF()
    private val selectRect = RectF()

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        width = w.toFloat()
        height = h.toFloat()
        val base = min(width, height)
        dpadUnit = base * 0.072f
        dpadCx = width * 0.15f
        dpadCy = height * 0.70f
        faceRadius = base * 0.078f
        faceCx = width * 0.84f
        faceCy = height * 0.70f
        shoulder.set(0f, 0f, width * 0.22f, height * 0.13f)
        shoulderR.set(width * 0.78f, 0f, width, height * 0.13f)
        val barW = width * 0.12f
        val barH = height * 0.09f
        selectRect.set(width * 0.36f - barW / 2f, height - barH * 1.4f,
            width * 0.36f + barW / 2f, height - barH * 0.4f)
        startRect.set(width * 0.50f - barW / 2f, height - barH * 1.4f,
            width * 0.50f + barW / 2f, height - barH * 0.4f)
        textPaint.textSize = base * 0.045f
    }

    private fun hit(x: Float, y: Float): Int {
        if (shoulder.contains(x, y)) return B_L
        if (shoulderR.contains(x, y)) return B_R
        if (selectRect.contains(x, y)) return B_SELECT
        if (startRect.contains(x, y)) return B_START

        val dx = x - dpadCx
        val dy = y - dpadCy
        if (hypot(dx, dy) <= dpadUnit * 1.8f && hypot(dx, dy) >= dpadUnit * 0.35f) {
            return if (abs(dx) > abs(dy)) {
                if (dx > 0) B_RIGHT else B_LEFT
            } else {
                if (dy > 0) B_DOWN else B_UP
            }
        }

        val offsets = arrayOf(
            floatArrayOf(0f, -faceRadius * 1.15f, B_TRIANGLE.toFloat()),
            floatArrayOf(faceRadius * 1.15f, 0f, B_CIRCLE.toFloat()),
            floatArrayOf(0f, faceRadius * 1.15f, B_CROSS.toFloat()),
            floatArrayOf(-faceRadius * 1.15f, 0f, B_SQUARE.toFloat()),
        )
        for (entry in offsets) {
            val cx = faceCx + entry[0]
            val cy = faceCy + entry[1]
            if (hypot(x - cx, y - cy) <= faceRadius * 1.05f) {
                return entry[2].toInt()
            }
        }
        return 0
    }

    private fun updateMask() {
        var mask = 0
        for (i in 0 until active.size()) {
            mask = mask or active.valueAt(i)
        }
        pressed.clear()
        for (i in 0 until active.size()) pressed.add(active.valueAt(i))
        PlayActivity.nativeSetButtons(mask)
        invalidate()
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                val index = event.actionIndex
                val id = event.getPointerId(index)
                val button = hit(event.getX(index), event.getY(index))
                if (button == 0) return false
                active.put(id, button)
                updateMask()
                return true
            }
            MotionEvent.ACTION_MOVE -> {
                if (active.size() == 0) return false
                for (i in 0 until event.pointerCount) {
                    val id = event.getPointerId(i)
                    if (active.indexOfKey(id) >= 0) {
                        val button = hit(event.getX(i), event.getY(i))
                        if (button != 0) active.put(id, button) else active.delete(id)
                    }
                }
                updateMask()
                return true
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> {
                val id = event.getPointerId(event.actionIndex)
                if (active.indexOfKey(id) < 0 && active.size() == 0) return false
                active.delete(id)
                updateMask()
                return true
            }
            MotionEvent.ACTION_CANCEL -> {
                active.clear()
                updateMask()
                return true
            }
        }
        return active.size() > 0
    }

    override fun onDetachedFromWindow() {
        active.clear()
        pressed.clear()
        PlayActivity.nativeSetButtons(0)
        super.onDetachedFromWindow()
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        drawDpad(canvas)
        drawFace(canvas)
        drawBar(canvas, shoulder, "L", B_L)
        drawBar(canvas, shoulderR, "R", B_R)
        drawBar(canvas, selectRect, "SELECT", B_SELECT)
        drawBar(canvas, startRect, "START", B_START)
    }

    private fun drawDpad(canvas: Canvas) {
        val paints = arrayOf(
            floatArrayOf(0f, -dpadUnit, B_UP.toFloat()),
            floatArrayOf(dpadUnit, 0f, B_RIGHT.toFloat()),
            floatArrayOf(0f, dpadUnit, B_DOWN.toFloat()),
            floatArrayOf(-dpadUnit, 0f, B_LEFT.toFloat()),
        )
        val rect = RectF()
        for (entry in paints) {
            val cx = dpadCx + entry[0]
            val cy = dpadCy + entry[1]
            rect.set(cx - dpadUnit * 0.55f, cy - dpadUnit * 0.55f,
                cx + dpadUnit * 0.55f, cy + dpadUnit * 0.55f)
            val paint = if (pressed.contains(entry[2].toInt())) pressedPaint else fillPaint
            canvas.drawRoundRect(rect, dpadUnit * 0.25f, dpadUnit * 0.25f, paint)
            canvas.drawRoundRect(rect, dpadUnit * 0.25f, dpadUnit * 0.25f, strokePaint)
        }
    }

    private fun drawFace(canvas: Canvas) {
        val buttons = arrayOf(
            floatArrayOf(0f, -faceRadius * 1.15f, B_TRIANGLE.toFloat()),
            floatArrayOf(faceRadius * 1.15f, 0f, B_CIRCLE.toFloat()),
            floatArrayOf(0f, faceRadius * 1.15f, B_CROSS.toFloat()),
            floatArrayOf(-faceRadius * 1.15f, 0f, B_SQUARE.toFloat()),
        )
        for (entry in buttons) {
            val cx = faceCx + entry[0]
            val cy = faceCy + entry[1]
            val paint = if (pressed.contains(entry[2].toInt())) pressedPaint else fillPaint
            canvas.drawCircle(cx, cy, faceRadius, paint)
            canvas.drawCircle(cx, cy, faceRadius, strokePaint)
        }
        val labelPaint = Paint(textPaint).apply { textSize = faceRadius * 0.9f }
        canvas.drawText("\u25B3", faceCx, faceCy - faceRadius * 1.15f + faceRadius * 0.32f, labelPaint)
        canvas.drawText("\u25CB", faceCx + faceRadius * 1.15f, faceCy + faceRadius * 0.32f, labelPaint)
        canvas.drawText("\u2715", faceCx, faceCy + faceRadius * 1.15f + faceRadius * 0.32f, labelPaint)
        canvas.drawText("\u25A1", faceCx - faceRadius * 1.15f, faceCy + faceRadius * 0.32f, labelPaint)
    }

    private fun drawBar(canvas: Canvas, rect: RectF, label: String, bit: Int) {
        val paint = if (pressed.contains(bit)) pressedPaint else fillPaint
        canvas.drawRoundRect(rect, rect.height() * 0.3f, rect.height() * 0.3f, paint)
        canvas.drawRoundRect(rect, rect.height() * 0.3f, rect.height() * 0.3f, strokePaint)
        canvas.drawText(label, rect.centerX(), rect.centerY() + textPaint.textSize * 0.35f,
            textPaint)
    }
}
