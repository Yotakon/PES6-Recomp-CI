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
 * Mandos tactiles sobre la superficie SDL. Cada dedo se traduce a un boton de
 * PSP y la mascara combinada se envia al host con nativeSetButtons(); el HLE
 * de sceCtrl la lee igual que un gamepad.
 *
 * Los toques fuera de un boton no se consumen: siguen a SDL.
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

    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0x38FFFFFF }
    private val pressedPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = 0x99FFC04D.toInt()
    }
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 3f
        color = 0x66FFFFFF
    }
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = 0xCCFFFFFF.toInt()
        textAlign = Paint.Align.CENTER
        typeface = android.graphics.Typeface.DEFAULT_BOLD
    }

    /** pointerId -> boton de PSP. */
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
    private val shoulderL = RectF()
    private val shoulderR = RectF()
    private val selectRect = RectF()
    private val startRect = RectF()

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        width = w.toFloat()
        height = h.toFloat()
        val base = min(width, height)
        dpadUnit = base * 0.074f
        dpadCx = width * 0.16f
        dpadCy = height * 0.72f
        faceRadius = base * 0.080f
        faceCx = width * 0.84f
        faceCy = height * 0.72f
        shoulderL.set(width * 0.02f, height * 0.03f, width * 0.20f, height * 0.12f)
        shoulderR.set(width * 0.80f, height * 0.03f, width * 0.98f, height * 0.12f)
        val barW = width * 0.11f
        val barH = height * 0.075f
        selectRect.set(
            width * 0.38f - barW / 2f, height - barH * 1.6f,
            width * 0.38f + barW / 2f, height - barH * 0.6f,
        )
        startRect.set(
            width * 0.50f - barW / 2f, height - barH * 1.6f,
            width * 0.50f + barW / 2f, height - barH * 0.6f,
        )
        textPaint.textSize = base * 0.045f
    }

    private fun hit(x: Float, y: Float): Int {
        if (shoulderL.contains(x, y)) return B_L
        if (shoulderR.contains(x, y)) return B_R
        if (selectRect.contains(x, y)) return B_SELECT
        if (startRect.contains(x, y)) return B_START

        val dx = x - dpadCx
        val dy = y - dpadCy
        val distance = hypot(dx, dy)
        if (distance <= dpadUnit * 1.9f && distance >= dpadUnit * 0.35f) {
            return if (abs(dx) > abs(dy)) {
                if (dx > 0) B_RIGHT else B_LEFT
            } else {
                if (dy > 0) B_DOWN else B_UP
            }
        }

        val buttons = arrayOf(
            floatArrayOf(0f, -faceRadius * 1.18f, B_TRIANGLE.toFloat()),
            floatArrayOf(faceRadius * 1.18f, 0f, B_CIRCLE.toFloat()),
            floatArrayOf(0f, faceRadius * 1.18f, B_CROSS.toFloat()),
            floatArrayOf(-faceRadius * 1.18f, 0f, B_SQUARE.toFloat()),
        )
        for (button in buttons) {
            val cx = faceCx + button[0]
            val cy = faceCy + button[1]
            if (hypot(x - cx, y - cy) <= faceRadius * 1.08f) {
                return button[2].toInt()
            }
        }
        return 0
    }

    private fun updateMask() {
        pressed.clear()
        var mask = 0
        for (i in 0 until active.size()) {
            val bit = active.valueAt(i)
            pressed.add(bit)
            mask = mask or bit
        }
        GameActivity.nativeSetButtons(mask)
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
        try {
            GameActivity.nativeSetButtons(0)
        } catch (_: Throwable) {
        }
        super.onDetachedFromWindow()
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        drawDpad(canvas)
        drawFace(canvas)
        drawBar(canvas, shoulderL, "L", B_L)
        drawBar(canvas, shoulderR, "R", B_R)
        drawBar(canvas, selectRect, "SELECT", B_SELECT)
        drawBar(canvas, startRect, "START", B_START)
    }

    private fun drawDpad(canvas: Canvas) {
        val buttons = arrayOf(
            floatArrayOf(0f, -dpadUnit, B_UP.toFloat()),
            floatArrayOf(dpadUnit, 0f, B_RIGHT.toFloat()),
            floatArrayOf(0f, dpadUnit, B_DOWN.toFloat()),
            floatArrayOf(-dpadUnit, 0f, B_LEFT.toFloat()),
        )
        val rect = RectF()
        for (button in buttons) {
            val cx = dpadCx + button[0]
            val cy = dpadCy + button[1]
            rect.set(
                cx - dpadUnit * 0.56f, cy - dpadUnit * 0.56f,
                cx + dpadUnit * 0.56f, cy + dpadUnit * 0.56f,
            )
            val paint = if (pressed.contains(button[2].toInt())) pressedPaint else fillPaint
            canvas.drawRoundRect(rect, dpadUnit * 0.24f, dpadUnit * 0.24f, paint)
            canvas.drawRoundRect(rect, dpadUnit * 0.24f, dpadUnit * 0.24f, strokePaint)
        }
    }

    private data class FaceButton(
        val dx: Float,
        val dy: Float,
        val bit: Int,
        val label: String,
    )

    private fun drawFace(canvas: Canvas) {
        val buttons = arrayOf(
            FaceButton(0f, -faceRadius * 1.18f, B_TRIANGLE, "\u25B3"),
            FaceButton(faceRadius * 1.18f, 0f, B_CIRCLE, "\u25CB"),
            FaceButton(0f, faceRadius * 1.18f, B_CROSS, "\u2715"),
            FaceButton(-faceRadius * 1.18f, 0f, B_SQUARE, "\u25A1"),
        )
        val labelPaint = Paint(textPaint).apply { textSize = faceRadius * 0.95f }
        for (button in buttons) {
            val cx = faceCx + button.dx
            val cy = faceCy + button.dy
            val paint = if (pressed.contains(button.bit)) pressedPaint else fillPaint
            canvas.drawCircle(cx, cy, faceRadius, paint)
            canvas.drawCircle(cx, cy, faceRadius, strokePaint)
            canvas.drawText(button.label, cx, cy + faceRadius * 0.33f, labelPaint)
        }
    }

    private fun drawBar(canvas: Canvas, rect: RectF, label: String, bit: Int) {
        val paint = if (pressed.contains(bit)) pressedPaint else fillPaint
        canvas.drawRoundRect(rect, rect.height() * 0.32f, rect.height() * 0.32f, paint)
        canvas.drawRoundRect(rect, rect.height() * 0.32f, rect.height() * 0.32f, strokePaint)
        val labelPaint = Paint(textPaint).apply { textSize = rect.height() * 0.46f }
        canvas.drawText(
            label, rect.centerX(), rect.centerY() + labelPaint.textSize * 0.35f, labelPaint,
        )
    }
}
