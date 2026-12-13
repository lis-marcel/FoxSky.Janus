package com.foxsky.janus.session

import com.foxsky.janus.crypto.SoftwareEcKey
import com.foxsky.janus.protocol.MsgType
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.Role
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class PairingTest {
    private val rig = LockRig()

    private fun tryPair(): PairingOutcome =
        rig.withConnection { Pairing(it, SoftwareEcKey.generate()).pairOwner(rig.lock.setupQr) }

    @Test
    fun ownerGetsUserId1AndLockKey() {
        val owner = rig.pairOwner()
        assertEquals(1, owner.credentials.userId)
        assertEquals(rig.lock.setupQr.lockId, owner.credentials.lockId)
        assertArrayEquals(rig.lock.lockPk, owner.credentials.lockPk)
        val users = rig.lock.users
        assertEquals(1, users.size)
        assertEquals(Role.OWNER, users[0].role)
        assertEquals("", users[0].name)         // PAIR_REQ nie przenosi nazwy
    }

    @Test
    fun ownerCanCommandRightAfterPairing() {
        val owner = rig.pairOwner()
        assertEquals(ResultCode.OK, rig.session(owner) { unlock() }.result)
    }

    @Test
    fun withoutWindowLockRefusesUnsigned() {
        assertEquals(PairingOutcome.WindowClosed, tryPair())
        assertTrue(rig.lock.users.isEmpty())
    }

    @Test
    fun windowLasts60Seconds() {
        rig.lock.openPairingWindow()
        rig.now += 60_000
        assertEquals(PairingOutcome.WindowClosed, tryPair())
    }

    @Test
    fun lockWithOwnerRefusesWindowAndPairing() {
        rig.pairOwner()
        assertFalse(rig.lock.openPairingWindow())
        assertEquals(PairingOutcome.WindowClosed, tryPair())
        assertEquals(1, rig.lock.users.size)
    }

    @Test
    fun windowClosesAfterSuccess() {
        rig.pairOwner()
        rig.lock.resetUsers()
        // Pusta lista, ale okno zamknęło udane parowanie: trzeba znowu przytrzymać X2.
        assertEquals(PairingOutcome.WindowClosed, tryPair())
    }

    @Test
    fun resetAllowsNewOwnerWithSameLockKey() {
        val first = rig.pairOwner()
        rig.lock.resetUsers()
        val second = rig.pairOwner()
        assertEquals(1, second.credentials.userId)
        assertArrayEquals(first.credentials.lockPk, second.credentials.lockPk)
        // Stary właściciel wypadł z listy razem z resetem.
        assertEquals(ResultCode.AUTH_FAILED, rig.session(first) { getStatus() }.result)
    }

    @Test
    fun lockRejectsConfirmWithWrongTag() {
        rig.lock.openPairingWindow()
        val outcome = rig.withConnection { transport ->
            val mitm = Mitm(transport)
            // Telefon bez kodu: tag_P z innym kluczem HMAC niż kod z naklejki.
            mitm.editRequest = { frame ->
                if (frame.type == MsgType.PAIR_CONFIRM) frame.also { it.payload[0] = (it.payload[0] + 1).toByte() } else frame
            }
            Pairing(mitm, SoftwareEcKey.generate()).pairOwner(rig.lock.setupQr)
        }
        // Odmowa jest podpisana, więc telefon może jej wierzyć.
        assertEquals(ResultCode.AUTH_FAILED, (outcome as PairingOutcome.Rejected).status)
        assertTrue(rig.lock.users.isEmpty())
    }
}
