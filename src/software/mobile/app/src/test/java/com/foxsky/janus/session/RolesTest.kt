package com.foxsky.janus.session

import com.foxsky.janus.crypto.SoftwareEcKey
import com.foxsky.janus.protocol.AddUserArgs
import com.foxsky.janus.protocol.LockState
import com.foxsky.janus.protocol.ResultCode
import com.foxsky.janus.protocol.Role
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** Lista użytkowników i role (protocol.md, „Użytkownicy i role”). */
class RolesTest {
    private val rig = LockRig()
    private val owner = rig.pairOwner()

    private fun newKey() = SoftwareEcKey.generate().publicKeyDer
    private fun add(by: Phone, role: Role, pk: ByteArray = newKey()) =
        rig.session(by) { addUser(AddUserArgs(pk, role, "")) }
    private fun remove(by: Phone, userId: Int) = rig.session(by) { removeUser(userId).result }

    @Test
    fun ownerAddsMembersWithLowestFreeIds() {
        val admin = rig.addMember(owner, Role.ADMIN, "Ania")
        val user = rig.addMember(owner, Role.USER, "Gość ✓")   // nazwa w UTF-8
        assertEquals(2, admin.credentials.userId)
        assertEquals(3, user.credentials.userId)
        val list = rig.session(owner) { listUsers() }.users!!
        assertEquals(listOf(1, 2, 3), list.map { it.userId })
        assertEquals(listOf(Role.OWNER, Role.ADMIN, Role.USER), list.map { it.role })
        assertEquals(listOf("", "Ania", "Gość ✓"), list.map { it.name })
    }

    @Test
    fun memberOpensWithDataFromInvite() {
        val user = rig.addMember(owner, Role.USER)
        assertEquals(ResultCode.OK, rig.session(user) { unlock() }.result)
        assertEquals(LockState.UNLOCKED, rig.lock.lockState)
    }

    @Test
    fun adminManagesOnlyUsers() {
        val admin = rig.addMember(owner, Role.ADMIN)
        val otherAdmin = rig.addMember(owner, Role.ADMIN)
        val user = rig.addMember(admin, Role.USER)
        assertEquals(ResultCode.FORBIDDEN, add(admin, Role.ADMIN).result)
        assertEquals(ResultCode.FORBIDDEN, remove(admin, otherAdmin.credentials.userId))
        assertEquals(ResultCode.FORBIDDEN, remove(admin, admin.credentials.userId))
        assertEquals(ResultCode.OK, remove(admin, user.credentials.userId))
    }

    @Test
    fun userCannotTouchList() {
        val user = rig.addMember(owner, Role.USER)
        assertEquals(ResultCode.FORBIDDEN, add(user, Role.USER).result)
        assertEquals(ResultCode.FORBIDDEN, rig.session(user) { listUsers() }.result)
        assertEquals(ResultCode.FORBIDDEN, remove(user, user.credentials.userId))
    }

    @Test
    fun ownerCannotBeAddedOrRemoved() {
        assertEquals(ResultCode.BAD_REQUEST, add(owner, Role.OWNER).result)    // OWNER tylko z parowania
        assertEquals(ResultCode.FORBIDDEN, remove(owner, 1))                   // także sam siebie
        val admin = rig.addMember(owner, Role.ADMIN)
        assertEquals(ResultCode.FORBIDDEN, remove(admin, 1))
    }

    @Test
    fun invalidKeyIsBadRequest() {
        val notOnCurve = SoftwareEcKey.generate().publicKeyDer.also { it[it.size - 1] = (it[it.size - 1] + 1).toByte() }
        val res = add(owner, Role.USER, notOnCurve)
        assertEquals(ResultCode.BAD_REQUEST, res.result)
        assertNull(res.addedUserId)
    }

    @Test
    fun duplicateKeyAndFullList() {
        val pk = newKey()
        assertEquals(ResultCode.OK, add(owner, Role.USER, pk).result)
        assertEquals(ResultCode.USER_EXISTS, add(owner, Role.USER, pk).result)
        repeat(6) { assertEquals(ResultCode.OK, add(owner, Role.USER).result) }    // 8 z 8
        assertEquals(ResultCode.USERS_FULL, add(owner, Role.USER).result)
        // Znany klucz przy pełnej liście: USER_EXISTS mówi telefonowi więcej.
        assertEquals(ResultCode.USER_EXISTS, add(owner, Role.USER, pk).result)
    }

    @Test
    fun removedUserLosesAccessAndSlotIsReused() {
        val user = rig.addMember(owner, Role.USER)
        assertEquals(ResultCode.OK, remove(owner, user.credentials.userId))
        assertEquals(ResultCode.AUTH_FAILED, rig.session(user) { unlock() }.result)
        assertEquals(ResultCode.NO_SUCH_USER, remove(owner, user.credentials.userId))
        assertEquals(user.credentials.userId, add(owner, Role.USER).addedUserId)
    }
}
