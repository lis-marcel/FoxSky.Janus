package com.foxsky.janus.session

import com.foxsky.janus.protocol.CommandCode
import com.foxsky.janus.protocol.LockState
import com.foxsky.janus.protocol.ResultCode
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Zwykła praca: komendy, status i odmowy, które zamek podpisuje. */
class LockSessionTest {
    private val rig = LockRig()
    private val owner = rig.pairOwner()

    @Test
    fun getStatusReportsSensors() {
        rig.lock.batteryPercent = 64
        rig.lock.charging = true
        val status = rig.session(owner) { getStatus() }.status!!
        assertEquals(LockState.LOCKED, status.lock)
        assertEquals(64, status.batteryPercent)
        assertTrue(status.charging)
    }

    @Test
    fun unlockAndLockInOneConnection() {
        val states = rig.session(owner) {
            listOf(unlock(), getStatus(), lock()).map { it.result to it.status!!.lock }
        }
        assertEquals(
            listOf(
                ResultCode.OK to LockState.UNLOCKED,
                ResultCode.OK to LockState.UNLOCKED,
                ResultCode.OK to LockState.LOCKED,
            ),
            states,
        )
    }

    @Test
    fun manualTurnIsVisibleInStatus() {
        rig.lock.lockState = LockState.UNLOCKED     // gałka przekręcona ręką
        assertEquals(LockState.UNLOCKED, rig.session(owner) { getStatus() }.status!!.lock)
    }

    @Test
    fun busyAppliesToEveryCommand() {
        rig.lock.busy = true
        for (res in rig.session(owner) { listOf(getStatus(), unlock()) }) {
            assertEquals(ResultCode.BUSY, res.result)
            assertEquals(LockState.UNKNOWN, res.status!!.lock)     // gałka w ruchu
        }
    }

    @Test
    fun lowBatteryRefusesOnlyMotion() {
        rig.lock.lowBattery = true
        val (status, unlock) = rig.session(owner) { getStatus() to unlock() }
        assertEquals(ResultCode.OK, status.result)
        assertEquals(ResultCode.LOW_BATTERY, unlock.result)
        assertEquals(LockState.LOCKED, unlock.status!!.lock)
    }

    @Test
    fun jamIsReportedAsMotionFailed() {
        rig.lock.motionFails = true
        val res = rig.session(owner) { unlock() }
        assertEquals(ResultCode.MOTION_FAILED, res.result)
        assertEquals(LockState.JAMMED, res.status!!.lock)
    }

    @Test
    fun faultRefusesMotionAndStays() {
        rig.lock.lockState = LockState.FAULT        // urwany przewód potencjometru
        val res = rig.session(owner) { unlock() }
        assertEquals(ResultCode.MOTION_FAILED, res.result)
        assertEquals(LockState.FAULT, res.status!!.lock)
    }

    @Test
    fun badRequestsAreSignedAndCarryStatus() {
        // Podpis poprawny, więc zamek zdradza stan także przy odmowie.
        val unknown = rig.session(owner) { execute(0x7F) }
        val withArgs = rig.session(owner) { execute(CommandCode.UNLOCK.code, byteArrayOf(1)) }
        for (res in listOf(unknown, withArgs)) {
            assertEquals(ResultCode.BAD_REQUEST, res.result)
            assertNotNull(res.status)
        }
        assertEquals(LockState.LOCKED, rig.lock.lockState)
    }

    @Test
    fun sessionReleasesLockForNextPhone() {
        rig.session(owner) { getStatus() }
        assertTrue(rig.lock.connect())              // po close zamek przyjmuje nowe połączenie
    }
}
