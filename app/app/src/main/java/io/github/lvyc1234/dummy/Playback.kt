package io.github.lvyc1234.dummy

import kotlin.math.*

object Playback {
    // REF MoveJ selects the first joint with the largest absolute angle change,
    // then derives all six motor speeds from that joint's reduction and travel.
    // The measured start may be outside the limits during limit recovery.
    fun durationMs(from: Q, to: Q, speed: Int): Long {
        require(speed in 1..100 && from.size == 6 && to.size == 6)
        require(from.all { it.isFinite() } && to.all { it.isFinite() })
        if (Robot.ref1) return from.indices.maxOf {
            ceil(abs(to[it]-from[it])*1000/Robot.rate(it,speed)).toLong()
        }
        val axis = from.indices.maxBy { abs(to[it] - from[it]) }
        val degrees = abs(to[axis] - from[axis])
        return ceil(degrees * Robot.reduction[axis] * 1000 / (36 * speed)).toLong()
    }

    fun transitionMs(from: Q, p: Point): Long =
        max(durationMs(from, p.q, p.speed), p.travelMs.toLong())

    // Caller still checks elapsed time, sample freshness, path safety and locks.
    // Never use a slow connection as a reason to take a large shortcut.
    fun canBlend(measured: Q, dest: Q, next: Q, speed: Int, latencyMs: Long): Boolean {
        if (speed !in 1..100 || latencyMs !in 0L..250L ||
            !Robot.legal(measured) || !Robot.legal(dest) || !Robot.legal(next)) return false
        val leadSeconds = (20 + latencyMs / 2).coerceAtMost(80) / 1000.0
        var a2 = 0.0
        var b2 = 0.0
        var dot = 0.0
        for (i in measured.indices) {
            val a = dest[i] - measured[i]
            val b = next[i] - dest[i]
            val allowance = (Robot.rate(i, speed) * leadSeconds).coerceIn(0.02, 0.8)
            if (abs(a) > allowance) return false
            a2 += a * a
            b2 += b * b
            dot += a * b
        }
        if (b2 < 1e-8 || a2 > 1.0) return false
        if (a2 < 1e-8) return true
        if (dot < 0.94 * sqrt(a2 * b2)) return false
        // Perpendicular distance from the waypoint to the replacement path,
        // in joint space. Even a shallow turn must miss by at most 0.10°.
        val error2 = (a2 * b2 - dot * dot) / (a2 + 2 * dot + b2)
        return error2 <= 0.10 * 0.10
    }
}
