package com.foxsky.janus.data

import com.foxsky.janus.crypto.SoftwareEcKey
import com.foxsky.janus.protocol.InviteQr
import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.protocol.Role
import com.foxsky.janus.session.LockCredentials
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Test

class PairedLockTest {
    private fun lock(name: String) = PairedLock(
        name,
        LockCredentials(LockId("0011223344556677"), SoftwareEcKey.generate().publicKeyDer, 1),
        Role.OWNER,
    )

    @Test
    fun inviteGivesNewPhoneWhatItNeeds() {
        val admin = lock("Drzwi wejściowe")
        val joined = PairedLock.fromInvite(InviteQr.parse(admin.inviteFor(4, Role.USER).format()))
        assertEquals(admin.lockId, joined.lockId)
        assertArrayEquals(admin.credentials.lockPk, joined.credentials.lockPk)
        assertEquals(4, joined.credentials.userId)
        assertEquals(Role.USER, joined.role)
        assertEquals("Drzwi wejściowe", joined.name)
    }

    @Test
    fun longLockNameIsCutOnCharacterBoundary() {
        // 15 × „ż” (2 B) = 30 B, emoji (4 B) już się nie mieści w 32 B.
        val name = "ż".repeat(15) + "🔒" + "dalej"
        val invite = lock(name).inviteFor(2, Role.ADMIN)
        assertEquals("ż".repeat(15), invite.lockName)
    }

    @Test
    fun emptyLockNameGetsDefault() {
        assertEquals("Zamek", PairedLock.fromInvite(lock("").inviteFor(2, Role.USER)).name)
    }
}
