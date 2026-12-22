package com.elrshelper.remote.ui

import android.app.Activity
import android.app.AlertDialog
import android.graphics.Typeface
import android.text.InputFilter
import android.text.InputType
import android.text.TextUtils
import android.view.Gravity
import android.view.ViewGroup
import android.view.WindowManager
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import com.elrshelper.remote.R
import com.elrshelper.remote.protocol.AuthorizedPeer
import com.elrshelper.remote.protocol.ManageCodec
import com.elrshelper.remote.protocol.PairsInfo
import java.util.Locale

/**
 * Connection management page: rename the module's BLE device name and list
 * every phone remembered by the module, marking the local phone. Individual
 * delete and clear-all actions are forwarded to the Activity.
 */
class ConnectionManageDialog(
    private val activity: Activity,
    private val onRename: (String) -> Unit,
    private val onDelete: (AuthorizedPeer) -> Unit,
    private val onClearAll: () -> Unit,
    private val onDismissed: () -> Unit
) {
    private val ctx = activity
    private val dp = { v: Int -> Ui.dp(ctx, v.toFloat()) }

    private val dialog: AlertDialog
    private val tvStatus: TextView
    private val etName: EditText
    private val btnSave: Button
    private val peerList: LinearLayout
    private val btnClearAll: Button
    private val deleteButtons = ArrayList<Button>()
    private var peers: List<AuthorizedPeer> = emptyList()
    private var canManage = false
    private var busy = false
    private var loadedName = ""

    init {
        val box = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(4))
        }
        val scroll = ScrollView(ctx).apply {
            isFillViewport = false
            addView(
                box,
                ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT
                )
            )
        }

        tvStatus = TextView(ctx).apply {
            textSize = 12f
            setTextColor(ctx.getColor(R.color.text_secondary))
            setPadding(0, 0, 0, dp(8))
        }
        box.addView(tvStatus)

        box.addView(TextView(ctx).apply {
            text = "模块蓝牙名称"
            textSize = 13f
            setTextColor(ctx.getColor(R.color.accent))
            setPadding(0, dp(6), 0, dp(4))
        })
        etName = EditText(ctx).apply {
            setBackgroundResource(R.drawable.bg_input)
            setTextColor(ctx.getColor(R.color.text_primary))
            setHintTextColor(ctx.getColor(R.color.text_muted))
            textSize = 15f
            hint = "ELRS-Helper-1234"
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
            filters = arrayOf(InputFilter.LengthFilter(ManageCodec.MAX_NAME_BYTES))
            isSingleLine = true
            setPadding(dp(12), 0, dp(12), 0)
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                dp(46)
            )
        }
        box.addView(etName)
        box.addView(TextView(ctx).apply {
            text = "默认名称在 ELRS-Helper 后带随机 4 位数；保存后在断开连接重新广播时生效。"
            textSize = 11f
            setTextColor(ctx.getColor(R.color.text_secondary))
            setPadding(0, dp(4), 0, 0)
        })
        btnSave = Button(ctx).apply {
            text = "保存蓝牙名称"
            Ui.styleDialogButton(this)
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                dp(40)
            ).apply { topMargin = dp(8) }
            setOnClickListener { submitName() }
        }
        box.addView(btnSave)

        box.addView(TextView(ctx).apply {
            text = "已配对设备"
            textSize = 13f
            setTextColor(ctx.getColor(R.color.accent))
            setPadding(0, dp(14), 0, dp(4))
        })
        peerList = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
        }
        box.addView(peerList)

        btnClearAll = Button(ctx).apply {
            text = "全部删除"
            Ui.styleDialogButton(this)
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                dp(40)
            ).apply { topMargin = dp(8) }
            setOnClickListener {
                if (!busy) onClearAll()
            }
        }
        box.addView(btnClearAll)

        dialog = AlertDialog.Builder(ctx)
            .setTitle("连接管理")
            .setView(scroll)
            .setNegativeButton("关闭", null)
            .create()
        dialog.setOnDismissListener { onDismissed() }
    }

    fun show() {
        if (dialog.isShowing) return
        dialog.show()
        Ui.styleDialogButtons(dialog)
        dialog.window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
    }

    fun dismiss() {
        if (dialog.isShowing) dialog.dismiss()
    }

    fun isShowing(): Boolean = dialog.isShowing

    fun setLoading(text: String) {
        busy = true
        tvStatus.setTextColor(ctx.getColor(R.color.text_secondary))
        tvStatus.text = text
        updateControls()
    }

    fun setContent(info: PairsInfo, canManage: Boolean) {
        this.canManage = canManage
        busy = false
        tvStatus.setTextColor(ctx.getColor(R.color.text_secondary))
        tvStatus.text = if (canManage) {
            "模块已配对 ${info.count} 台设备，本机已标记"
        } else {
            "当前为只读/未配对连接：可查看列表和全部删除；配对后可改名及删除单个设备"
        }
        val newName = info.bleName
        val currentText = etName.text.toString()
        if (newName != loadedName && (currentText.isEmpty() || currentText == loadedName)) {
            etName.setText(newName)
        }
        loadedName = newName
        renderPeers(info.peers)
        updateControls()
    }

    fun setBusy(busy: Boolean, status: String? = null) {
        this.busy = busy
        if (status != null) {
            tvStatus.setTextColor(ctx.getColor(R.color.text_secondary))
            tvStatus.text = status
        }
        updateControls()
    }

    fun setError(text: String) {
        busy = false
        tvStatus.setTextColor(ctx.getColor(R.color.danger))
        tvStatus.text = text
        updateControls()
    }

    private fun submitName() {
        if (!canManage) {
            Toast.makeText(ctx, "只读模式下请先配对", Toast.LENGTH_SHORT).show()
            return
        }
        if (busy) return
        val name = etName.text.toString().trim()
        if (!ManageCodec.isValidBleName(name)) {
            etName.error = "名称需为 1–${ManageCodec.MAX_NAME_BYTES} 字节的可显示字符"
            etName.requestFocus()
            return
        }
        etName.error = null
        onRename(name)
    }

    private fun renderPeers(list: List<AuthorizedPeer>) {
        peers = list
        peerList.removeAllViews()
        deleteButtons.clear()
        if (list.isEmpty()) {
            peerList.addView(TextView(ctx).apply {
                text = "暂无已配对设备"
                textSize = 13f
                setTextColor(ctx.getColor(R.color.text_secondary))
                setPadding(0, dp(8), 0, dp(8))
            })
            return
        }
        for ((index, peer) in list.withIndex()) {
            val row = LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(0, dp(7), 0, dp(7))
            }
            val infoCol = LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            }
            val label = peer.name.ifEmpty { "已配对设备 ${index + 1}" }
            infoCol.addView(TextView(ctx).apply {
                text = if (peer.current) "$label（本机）" else label
                textSize = 14f
                setTypeface(Typeface.DEFAULT, if (peer.current) Typeface.BOLD else Typeface.NORMAL)
                setTextColor(ctx.getColor(if (peer.current) R.color.accent else R.color.text_primary))
                isSingleLine = true
                ellipsize = TextUtils.TruncateAt.END
            })
            infoCol.addView(TextView(ctx).apply {
                text = String.format(Locale.US, "ID %08X", peer.id)
                textSize = 11f
                setTextColor(ctx.getColor(R.color.text_secondary))
            })
            row.addView(infoCol)
            val del = Button(ctx).apply {
                text = "删除"
                Ui.styleDialogButton(this)
                layoutParams = LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    dp(36)
                ).apply { marginStart = dp(8) }
                setOnClickListener {
                    if (canManage && !busy) onDelete(peer)
                }
            }
            deleteButtons.add(del)
            row.addView(del)
            peerList.addView(row)
        }
    }

    private fun updateControls() {
        etName.isEnabled = canManage && !busy
        btnSave.isEnabled = canManage && !busy
        for (b in deleteButtons) {
            b.isEnabled = canManage && !busy
        }
        btnClearAll.isEnabled = peers.isNotEmpty() && !busy
        btnClearAll.text = if (peers.isNotEmpty()) "全部删除（${peers.size}）" else "全部删除"
    }
}
