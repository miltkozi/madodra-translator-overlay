package dev.miltkozi.madodra

import org.json.JSONObject

internal object Pfml3Prompt {
    private const val START = "<|plamo:tag|>dataset<|plamo:msg|>translation"
    private const val INPUT = "<|plamo:tag|>input<|plamo:key|>lang<|plamo:val|>ja<|plamo:msg|>"
    private const val OUTPUT = "<|plamo:tag|>output<|plamo:key|>lang<|plamo:val|>ko<|plamo:msg|>"

    private fun safe(value: String) = value.replace("<|plamo:", "&lt;|plamo:")

    // MobileEngine already matched the bundled glossary and user overrides.
    // The GGUF template puts those matches immediately before the current input.
    fun format(task: JSONObject, historyLimit: Int = 4): String = buildString {
        val input = task.getString("input")
        require(input.isNotBlank())
        append(START)
        if (task.optBoolean("dialogue")) task.optJSONArray("context")?.let { history ->
            for (i in (history.length() - historyLimit.coerceIn(0, 4)).coerceAtLeast(0) until history.length()) {
                val pair = history.getJSONObject(i)
                append(INPUT).append(safe(pair.getString("source")))
                append(OUTPUT).append(safe(pair.getString("target")))
            }
        }
        task.optJSONArray("terms")?.let { terms ->
            if (terms.length() > 0) append("<|plamo:tag|>glossary")
            for (i in 0 until terms.length()) {
                val pair = terms.getJSONObject(i)
                append("<|plamo:index|>").append(safe(pair.getString("source")))
                append("<|plamo:item|>").append(safe(pair.getString("target")))
            }
        }
        append(INPUT).append(safe(input)).append(OUTPUT)
    }
}
