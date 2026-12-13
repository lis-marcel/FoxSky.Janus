package com.foxsky.janus.protocol

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test

class CommandDataTest {
    private val pk = ByteArray(Proto.PK_LEN) { 0x11 }

    @Test
    fun addUserArgsRoundTripWithPolishName() {
        val name = "Ania Żółć"   // 9 znaków, 13 B w UTF-8
        val decoded = AddUserArgs.decode(AddUserArgs(pk, Role.ADMIN, name).encode())
        assertEquals(Role.ADMIN, decoded.role)
        assertEquals(name, decoded.name)
        assertArrayEquals(pk, decoded.pk)
    }

    @Test
    fun nameLimitIsInBytesNotCharacters() {
        // 9 liter "ż" to 9 znaków, ale 18 B UTF-8: ponad limit 16 B
        assertThrows(ProtocolException::class.java) { AddUserArgs(pk, Role.USER, "żżżżżżżżż") }
    }

    @Test
    fun ownerRoleDecodesSoLockCanAnswerBadRequest() {
        val args = AddUserArgs(pk, Role.OWNER, "").encode()
        assertEquals(Role.OWNER, AddUserArgs.decode(args).role)
    }

    @Test
    fun roleZeroIsNotARole() {
        val args = concat(pk, u8Bytes(0, 0))
        assertThrows(ProtocolException::class.java) { AddUserArgs.decode(args) }
    }

    @Test
    fun brokenUtf8IsRejected() {
        val args = concat(pk, u8Bytes(Role.USER.code, 1), byteArrayOf(0xC3.toByte()))
        assertThrows(ProtocolException::class.java) { AddUserArgs.decode(args) }
    }

    @Test
    fun userListRoundTrip() {
        val users = listOf(UserEntry(1, Role.OWNER, ""), UserEntry(3, Role.USER, "Ania"))
        val decoded = UserListData.decode(UserListData.encode(users))
        assertEquals(listOf(1, 3), decoded.map { it.userId })
        assertEquals(listOf(Role.OWNER, Role.USER), decoded.map { it.role })
        assertEquals("Ania", decoded[1].name)
    }

    @Test
    fun truncatedUserListIsRejected() {
        val data = UserListData.encode(listOf(UserEntry(2, Role.USER, "Ania")))
        assertThrows(ProtocolException::class.java) { UserListData.decode(data.copyOf(data.size - 1)) }
    }

    @Test
    fun addUserDataAndRemoveUserArgs() {
        assertEquals(4, AddUserData.decode(AddUserData.encode(4)))
        assertThrows(ProtocolException::class.java) { AddUserData.decode(u8Bytes(0)) }
        assertEquals(2, RemoveUserArgs.decode(RemoveUserArgs.encode(2)))
    }
}
