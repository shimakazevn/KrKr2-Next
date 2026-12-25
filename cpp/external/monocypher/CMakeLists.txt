# Monocypher 4.0.2, unchanged (CC-0 or BSD 2-clause, see LICENCE.md), from monocypher-4.0.2.tar.gz of its release,
# SHA-256 38d07179738c0c90677dba3ceb7a7b8496bcfea758ba1a53e803fed30ae0879c: XChaCha20-Poly1305 and Ed25519 for patches (environ/PatchCrypto.h).
add_library(monocypher STATIC monocypher.c monocypher-ed25519.c)
target_include_directories(monocypher PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
