#pragma once
// A large read-only image that is put together from pieces of other memory, each part of it only when somebody reads it.
// Reading is the same as with any other memory; a part that nobody reads costs neither copying nor memory.
// For readers inside this program only: the system cannot fill a part that is given to it unread (a write to a file).
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>
namespace rsr
{
struct DemandPiece
{
    std::size_t at;
    const std::uint8_t *from;
    std::size_t count;
};
// Reads a few bytes here and there of any image. One that is made on demand is asked for what it is made of, so that no
// part is made for them.
class ImageReader
{
    std::span<const std::uint8_t> image;
    const void *parts;

  public:
    explicit ImageReader(std::span<const std::uint8_t> whole);
    void copy(std::size_t at, void *to, std::size_t count) const;
};
class DemandImage
{
    friend class ImageReader;
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    static constexpr std::size_t part = 16 * 1024; // made at once, whole pages
    // pieces: sorted, one right behind the other, from 0 to size. owner keeps what they point to.
    DemandImage(std::size_t size, std::vector<DemandPiece> pieces, std::shared_ptr<const void> owner);
    ~DemandImage();
    DemandImage(const DemandImage &) = delete;
    DemandImage &operator=(const DemandImage &) = delete;
    std::span<const std::uint8_t> span() const;
    std::size_t filled_bytes() const;
    // Whether address is in such an image: an access violation there is a part that was not read before, not a fault.
    static bool holds(const void *address);
};
}
