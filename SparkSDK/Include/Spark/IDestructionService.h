/**
 * @file IDestructionService.h
 * @brief Register fracture patterns and trigger destruction.
 *
 * Game-thread contract. The host owns the service, which a module borrows for
 * one call. No arguments or callbacks are retained by reference. Content and
 * file operations can allocate and are intended for setup or explicit actions.
 */
#pragma once

#include <Spark/NativeTypes.h>
#include <cstdint>
#include <string>
#include <vector>

namespace Spark
{
    // =============================================================================
    // FracturePiece
    // =============================================================================

    /**
 * @brief A single debris piece created when an object is destroyed.
 */
    struct FracturePiece
    {
        std::string name;                       ///< Piece identifier
        std::string meshName;                   ///< Mesh asset name for this debris
        DirectX::XMFLOAT3 localOffset{0, 0, 0}; ///< Offset from parent center
        float mass = 1.0f;                      ///< Physics mass
        float lifetime = 10.0f;                 ///< Seconds before debris is cleaned up
        float scatterForce = 5.0f;              ///< Force applied at fracture
    };

    // =============================================================================
    // FracturePattern
    // =============================================================================

    /**
 * @brief Defines how an object breaks apart — a collection of debris pieces.
 */
    class FracturePattern
    {
      public:
        /** @brief Add a piece to the pattern. */
        void AddPiece(const FracturePiece& piece) { m_pieces.push_back(piece); }

        /** @brief Get all pieces. */
        const std::vector<FracturePiece>& GetPieces() const { return m_pieces; }

        /** @brief Set the destruction sound effect. */
        void SetDestructionSound(const std::string& sound) { m_destructionSound = sound; }
        const std::string& GetDestructionSound() const { return m_destructionSound; }

        /** @brief Set the particle effect name for destruction. */
        void SetParticleEffect(const std::string& effect) { m_particleEffect = effect; }
        const std::string& GetParticleEffect() const { return m_particleEffect; }

      private:
        std::vector<FracturePiece> m_pieces;
        std::string m_destructionSound;
        std::string m_particleEffect;
    };

    /// The runtime copies each registered pattern.
    class IDestructionService
    {
      public:
        virtual ~IDestructionService() = default;
        virtual void RegisterPattern(const std::string& name, const FracturePattern& pattern) = 0;
        virtual void ForceDestroy(uint32_t entityId, float force) = 0;
    };
} // namespace Spark
