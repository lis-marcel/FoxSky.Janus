package com.foxsky.janus.data

import com.foxsky.janus.crypto.SoftwareEcKey
import com.foxsky.janus.protocol.LockId
import com.foxsky.janus.protocol.Role
import com.foxsky.janus.session.LockCredentials
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class LockStoreTest {
    private var saved: String? = null
    private fun store() = LockStore(read = { saved }, write = { saved = it })

    private fun lock(id: String, name: String = "Drzwi; wejściowe\n", demo: Boolean = false) = PairedLock(
        name,
        LockCredentials(LockId(id), SoftwareEcKey.generate().publicKeyDer, 2),
        Role.ADMIN,
        demo,
    )

    @Test
    fun survivesRestart() {
        val original = lock("0011223344556677")
        store().put(original)
        val restored = store().locks.value.single()        // nowy obiekt czyta to, co zapisał poprzedni
        assertEquals(original.lockId, restored.lockId)
        assertArrayEquals(original.credentials.lockPk, restored.credentials.lockPk)
        assertEquals(2, restored.credentials.userId)
        assertEquals(Role.ADMIN, restored.role)
        assertEquals("Drzwi; wejściowe\n", restored.name)   // separator i nowa linia w nazwie
    }

    @Test
    fun sameLockIdReplacesAndRemoveDeletes() {
        val s = store()
        s.put(lock("0011223344556677", "stary"))
        s.put(lock("8899AABBCCDDEEFF"))
        s.put(lock("0011223344556677", "nowy"))
        assertEquals(listOf("8899AABBCCDDEEFF", "0011223344556677"), s.locks.value.map { it.lockId.hex })
        assertEquals("nowy", s.find(LockId("0011223344556677"))!!.name)
        s.remove(LockId("8899AABBCCDDEEFF"))
        assertNull(store().find(LockId("8899AABBCCDDEEFF")))
    }

    @Test
    fun demoLocksAreNotSaved() {
        val s = store()
        s.put(lock("0011223344556677", demo = true))
        assertEquals(1, s.locks.value.size)
        assertEquals(0, store().locks.value.size)
    }

    @Test
    fun brokenLineSkipsOnlyThatLock() {
        store().put(lock("0011223344556677"))
        saved = saved + "\n1;zepsuty;wiersz"
        assertEquals(1, store().locks.value.size)
    }
}
