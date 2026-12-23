// Original framing adapter to the already-authored optional Oodle callback.
// Uses Alpha's native uncompressed RPAK header + ordinary Oodle payload route;
// no proprietary decoder or unfinished stock Snowflake implementation copied.
#include "formats/rpak_other_codecs.hpp"
#include "formats/wrap.hpp"
namespace rsr
{
OodleRpakProfile inspect_oodle_rpak(std::span<const std::uint8_t> source)
{
    View v{source};
    v.require(0, 8);
    OodleRpakProfile profile;
    profile.version = v.u16(4);
    if (v.u32(0) != 0x6b615052 || (profile.version != 7 && profile.version != 8))
        throw Error("Oodle RPAK requires a native v7/v8 container profile");
    profile.header_bytes = profile.version == 7 ? 88 : 128;
    v.require(0, profile.header_bytes);
    const auto flags = v.u16(6);
    if ((flags & 0x8300u) != 0x200u)
        throw Error("Oodle RPAK has unknown or conflicting compression flags");
    const std::uint64_t maximum = std::uint64_t(8) * 1024 * 1024 * 1024, stored = v.u64(24),
                        expanded = v.u64(profile.version == 7 ? 40 : 48);
    if (source.size() <= profile.header_bytes || source.size() > maximum || expanded <= profile.header_bytes ||
        expanded > maximum)
        throw Error("Oodle RPAK lengths exceed native header/8 GiB bounds");
    profile.stored_payload_bytes = source.size() - profile.header_bytes;
    profile.decoded_payload_bytes = expanded - profile.header_bytes;
    // Alpha's Oodle-specific route describes cmpSize as payload bytes, unlike
    // generic package framing. Admit either explicitly size-checked convention;
    // never use the declared number to read beyond the physical supplied payload.
    if (stored == profile.stored_payload_bytes)
        profile.stored_size_excludes_header = true;
    else if (stored != source.size())
        throw Error("Oodle RPAK stored size matches neither bounded native framing convention");
    return profile;
}
Bytes decode_oodle_rpak(std::span<const std::uint8_t> source)
{
    const auto profile = inspect_oodle_rpak(source);
    auto payload = decode_oodle_payload(source.subspan(profile.header_bytes),
                                        static_cast<std::size_t>(profile.decoded_payload_bytes));
    Bytes decoded;
    decoded.reserve(profile.header_bytes + payload.size());
    decoded.insert(decoded.end(), source.begin(), source.begin() + profile.header_bytes);
    decoded.insert(decoded.end(), payload.begin(), payload.end());
    return decoded;
}
Bytes decode_profile_stream(std::span<const std::uint8_t> source, std::size_t decoded_size, ProfileStreamCodec codec)
{
    if (codec == ProfileStreamCodec::oodle)
        return decode_oodle_payload(source, decoded_size);
    if (codec == ProfileStreamCodec::none)
    {
        if (source.size() != decoded_size)
            throw Error("Uncompressed profile payload extent differs from its declared decoded size");
        return Bytes(source.begin(), source.end());
    }
    if (codec == ProfileStreamCodec::snowflake)
        throw Error("Snowflake profile remains guarded: the saved Alpha streamed decoder was explicitly marked "
                    "unfinished, with no faithful verified adapter");
    if (codec == ProfileStreamCodec::rtech)
        throw Error("Headerless RTech stream framing requires a separately verified profile; use the existing "
                    "native RPAK container decoder");
    throw Error("Unknown native streamed compression tag");
}
}
