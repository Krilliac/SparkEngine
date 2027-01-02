/**
 * @file TestPacketValidatorReal.cpp
 * @brief Production-linked packet validation regression tests.
 */

#include "TestFramework.h"
#include "Engine/Networking/NetworkManager.h"
#include "Engine/Networking/PacketValidator.h"

using namespace Spark::Net;

TEST(PacketValidatorReal_UnknownCustomTypeRequiresAuthentication)
{
    PacketValidator validator;
    NetworkMessage message;
    message.type = static_cast<MessageType>(static_cast<uint16_t>(MessageType::UserDefined) + 7);

    auto rejected = validator.ValidatePacket(message, false, true);
    EXPECT_FALSE(rejected.valid);
    EXPECT_EQ(static_cast<int>(rejected.violation), static_cast<int>(PacketViolation::Unauthenticated));
    EXPECT_EQ(validator.GetStatistics().rejectedUnauthenticated, 1u);

    auto accepted = validator.ValidatePacket(message, true, true);
    EXPECT_TRUE(accepted.valid);
}

TEST(PacketValidatorReal_RegisteredCustomSchemaStillEnforcesPolicy)
{
    PacketValidator validator;
    const auto customType = static_cast<MessageType>(static_cast<uint16_t>(MessageType::UserDefined) + 8);
    validator.RegisterSchema(customType, {.minPayloadSize = 4,
                                          .maxPayloadSize = 4,
                                          .requiresAuth = true,
                                          .allowedFromClient = false,
                                          .allowedFromServer = true});

    NetworkMessage message;
    message.type = customType;
    message.payload.resize(3);
    EXPECT_FALSE(validator.ValidatePacket(message, true, false).valid);

    message.payload.resize(4);
    auto wrongDirection = validator.ValidatePacket(message, true, true);
    EXPECT_FALSE(wrongDirection.valid);
    EXPECT_EQ(static_cast<int>(wrongDirection.violation), static_cast<int>(PacketViolation::DirectionViolation));

    EXPECT_TRUE(validator.ValidatePacket(message, true, false).valid);
}

TEST(PacketValidatorReal_ConnectionAndAckSchemasMatchConsumers)
{
    PacketValidator validator;
    NetworkMessage message;

    // ConnectAccepted (v2) is exactly client ID + server time + echoed protocol version + ServerHello.
    message.type = MessageType::ConnectAccepted;
    message.payload.resize(10); // the version-1 layout
    EXPECT_FALSE(validator.ValidatePacket(message, false, false).valid);
    message.payload.resize(154);
    EXPECT_FALSE(validator.ValidatePacket(message, false, false).valid);
    message.payload.resize(155);
    EXPECT_TRUE(validator.ValidatePacket(message, false, false).valid);
    message.payload.resize(156);
    EXPECT_FALSE(validator.ValidatePacket(message, false, false).valid);

    // ClientFinished (v2) is a length-prefixed name of at most 64 bytes, client to server only.
    message.type = MessageType::ClientFinished;
    message.payload.resize(1);
    EXPECT_FALSE(validator.ValidatePacket(message, true, true).valid);
    message.payload.resize(2);
    EXPECT_TRUE(validator.ValidatePacket(message, true, true).valid);
    // An empty name followed by 64 trailing bytes is not a 64-byte name.
    message.payload.resize(2 + 64);
    const auto trailing = validator.ValidatePacket(message, true, true);
    EXPECT_FALSE(trailing.valid);
    EXPECT_EQ(static_cast<int>(trailing.violation), static_cast<int>(PacketViolation::BadString));
    NetBuffer maxName;
    maxName.WriteString(std::string(64, 'A'));
    message.payload = maxName.GetData();
    EXPECT_TRUE(validator.ValidatePacket(message, true, true).valid);
    NetBuffer tooLong;
    tooLong.WriteString(std::string(65, 'A'));
    message.payload = tooLong.GetData();
    const auto oversized = validator.ValidatePacket(message, true, true);
    EXPECT_FALSE(oversized.valid);
    EXPECT_EQ(static_cast<int>(oversized.violation), static_cast<int>(PacketViolation::PayloadTooLarge));
    message.payload.assign(2, 0);
    EXPECT_FALSE(validator.ValidatePacket(message, true, false).valid);

    // Connect needs at least handshake magic + protocol version + an (empty) name prefix.
    message.type = MessageType::Connect;
    message.payload.resize(7);
    EXPECT_FALSE(validator.ValidatePacket(message, false, true).valid);
    message.payload.resize(8);
    EXPECT_TRUE(validator.ValidatePacket(message, false, true).valid);

    message.type = MessageType::Ack;
    message.payload.resize(7);
    EXPECT_FALSE(validator.ValidatePacket(message, true, true).valid);
    message.payload.resize(8);
    EXPECT_TRUE(validator.ValidatePacket(message, true, true).valid);
    message.payload.resize(9);
    EXPECT_FALSE(validator.ValidatePacket(message, true, true).valid);
}
