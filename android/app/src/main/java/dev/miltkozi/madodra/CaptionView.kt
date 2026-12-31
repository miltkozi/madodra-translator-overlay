package dev.miltkozi.madodra

import android.content.Context
import android.graphics.*
import android.text.Layout
import android.text.StaticLayout
import android.text.TextPaint
import android.view.View
import androidx.core.graphics.withClip

internal class CaptionView(context: Context) : View(context) {
    var marker: Box? = null
    var drewMarker = false
    var captions = emptyList<Caption>()
    var mode = Mode.STORY
    var inPlace = false
    private var sourceWidth = 1
    private var sourceHeight = 1
    private var transform = CaptureTransform(1, 1, 1, 1)
    var captureArea: CaptureArea? = null
        set(value) {
            field = value
            updateTransform()
        }

    private fun updateTransform() {
        if (width <= 0 || height <= 0) return
        transform = captureArea?.transform(sourceWidth, sourceHeight)
            ?: CaptureTransform(width, height, sourceWidth, sourceHeight)
    }

    fun sourceSize(w: Int, h: Int) {
        if (w == sourceWidth && h == sourceHeight) return
        sourceWidth = w
        sourceHeight = h
        updateTransform()
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        updateTransform()
    }

    var safe = SafeArea()
    val subtitleBar get() = safe.subtitle(width, height)
    private val ink = TextPaint(Paint.ANTI_ALIAS_FLAG or Paint.SUBPIXEL_TEXT_FLAG).apply { typeface = Typeface.DEFAULT_BOLD }
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val glyphs = Rect()
    private val target = RectF()
    private val patchPaint = Paint(Paint.FILTER_BITMAP_FLAG)

    override fun onDraw(canvas: Canvas) {
        marker?.let { box ->
            val cell = box.w / 8f
            for (y in 0..7) for (x in 0..7) {
                val l = box.x + x * cell
                val t = box.y + y * cell
                paint.color = markerColor(x, y)
                canvas.drawRect(l, t, l + cell, t + cell, paint)
            }
            drewMarker = true
            return
        }
        if (captions.isEmpty()) return
        if (width <= 0 || height <= 0) return
        fun map(box: Box) = transform.displayBox(box)
        fun plate(r: Box, color: Int, radius: Float) {
            paint.color = color
            canvas.drawRoundRect(r.x.toFloat(), r.y.toFloat(), r.right.toFloat(), r.bottom.toFloat(), radius, radius, paint)
        }
        fun write(r: Box, text: String, light: Boolean, maxSize: Float, left: Boolean = false,
                  singleLine: Boolean = false) {
            if (r.w <= 0 || r.h <= 0) return
            ink.color = if (light) Color.WHITE else Color.BLACK
            ink.setShadowLayer(2f, 0f, 1f, if (light) Color.BLACK else Color.WHITE)
            ink.textSize = maxSize.coerceAtLeast(1f)
            // Match visible Hangul ink to the Japanese baseline, independent
            // of display density, the erase padding and the ruby height.
            ink.getTextBounds("한글", 0, 2, glyphs)
            ink.textSize *= maxSize / glyphs.height().coerceAtLeast(1)
            // For a single line fit actual Korean ink, not the font's ascent/descent padding.
            if ('\n' !in text) {
                ink.getTextBounds(text, 0, text.length, glyphs)
                val scale = minOf(1f, (r.w - 4).coerceAtLeast(1) / ink.measureText(text).coerceAtLeast(1f),
                    (r.h - 2).coerceAtLeast(1).toFloat() / glyphs.height().coerceAtLeast(1))
                if (singleLine || scale >= .6f) {
                    ink.textSize *= scale
                    ink.getTextBounds(text, 0, text.length, glyphs)
                    canvas.withClip(r.x, r.y, r.right, r.bottom) {
                        drawText(text, if (left) r.x.toFloat() else r.x + (r.w - ink.measureText(text)) / 2f,
                            r.y + (r.h - glyphs.height()) / 2f - glyphs.top, ink)
                    }
                    return
                }
            }
            fun layout() = StaticLayout.Builder.obtain(text, 0, text.length, ink, r.w)
                .setAlignment(if (left) Layout.Alignment.ALIGN_NORMAL else Layout.Alignment.ALIGN_CENTER).setIncludePad(false)
                .build()
            var lines = layout()
            while (lines.height > r.h && ink.textSize > 1f) {
                ink.textSize *= .88f
                lines = layout()
            }
            canvas.withClip(r.x, r.y, r.right, r.bottom) {
                translate(r.x.toFloat(), r.y + (r.h - lines.height) / 2f)
                lines.draw(this)
            }
        }
        if (mode == Mode.STORY && !inPlace) {
            val bar = subtitleBar
            plate(bar, 0xff10111d.toInt(), 18f)
            write(bar, captions.joinToString("  ") { it.text }, true, context.dp(21).toFloat())
            return
        }
        fun erase(p: Box, patch: Bitmap?, background: Int) {
            if (patch != null) {
                target.set(transform.displayX(p.x), transform.displayY(p.y),
                    transform.displayX(p.right), transform.displayY(p.bottom))
                canvas.drawBitmap(patch, null, target, patchPaint)
            } else if (background != Color.BLACK) plate(map(p), background, 0f)
        }
        for (c in captions) {
            if (c.ticker) {
                val r = map(c.placement)
                plate(r, c.background, r.tickerRadius())
            } else if (!inPlace) plate(map(c.placement), 0xff181629.toInt(), 6f)
            else {
                erase(c.placement, c.patch, c.background)
                for (extra in c.extensions) erase(extra.placement, extra.bitmap, c.background)
            }
        }
        for (c in captions) {
            val r = map(c.leftColumn ?: c.textBox)
            val text = if (c.singleLine) c.text.replace('\n', ' ') else c.text
            write(if (c.ticker) r.tickerText() else r, text, c.ticker || Color.luminance(c.background) < .43f,
                (c.glyphHeight / transform.scale).toFloat(), left = c.leading || c.leftColumn != null,
                singleLine = c.singleLine)
        }
    }
}
