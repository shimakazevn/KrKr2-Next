package org.tvp.kirikiri2

import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.Intent
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.media.MediaScannerConnection
import android.net.Uri
import android.os.Environment
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import java.io.File

/** "Saved at ...  | Open |" over the game for a while, when the game has taken a picture of itself. Touches beside it go to the game. */
class PictureNotice(private val activity: Activity) {
    private fun dp(n: Int) = (n * activity.resources.displayMetrics.density).toInt()

    private val text = TextView(activity).apply {
        setTextColor(Color.WHITE)
        textSize = 14f
        maxLines = 2
        ellipsize = TextUtils.TruncateAt.MIDDLE
        maxWidth = dp(420)
    }
    private val open = TextView(activity).apply {
        setText(R.string.open)
        setTextColor(0xFFFFD54F.toInt())
        textSize = 15f
        setTypeface(typeface, android.graphics.Typeface.BOLD)
        setPadding(dp(20), dp(12), dp(20), dp(12))
        setOnClickListener { show() }
    }
    val view = LinearLayout(activity).apply {
        gravity = Gravity.CENTER_VERTICAL
        setPadding(dp(18), dp(4), dp(4), dp(4))
        background = GradientDrawable().apply { setColor(0xE6202020.toInt()); cornerRadius = dp(10).toFloat() }
        addView(text)
        addView(open)
        visibility = View.GONE
    }
    val place = FrameLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL)
        .apply { bottomMargin = dp(56) }
    private val hide = Runnable { view.visibility = View.GONE }
    private var picture: Uri? = null
    private var wanted = false

    fun saved(file: File) {
        picture = null
        wanted = false
        // So that it is in the gallery, and has an address that other apps may read
        MediaScannerConnection.scanFile(activity, arrayOf(file.path), null) { _, uri ->
            activity.runOnUiThread {
                picture = uri
                if (wanted) show()
            }
        }
        @Suppress("DEPRECATION")
        val where = file.path.removePrefix(Environment.getExternalStorageDirectory().path + "/")
        text.text = activity.getString(R.string.picture_saved, where)
        view.visibility = View.VISIBLE
        view.removeCallbacks(hide)
        view.postDelayed(hide, 6000)
    }

    private fun show() {
        val uri = picture ?: run { wanted = true; return }
        wanted = false
        hide.run()
        try {
            activity.startActivity(Intent(Intent.ACTION_VIEW).setDataAndType(uri, activity.contentResolver.getType(uri) ?: "image/*")
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION))
        } catch (e: ActivityNotFoundException) {
            Toast.makeText(activity, R.string.no_viewer, Toast.LENGTH_LONG).show()
        }
    }
}
