#pragma once
// Where the devices and the endpoints of an application are kept, as the logic of patching and routing sees them. The platform's
// registry (pxs-qt's Devices) implements it over its transport, so that every change made here also opens, closes and tells what it
// has to; `RegistryStore` implements it over a plain `Registry`, for a tool without a transport and for the tests.
#include <pxs/core/device/device.h>

#include <cstdint>
#include <vector>

namespace pxs::core::device {

// What can be read: the devices and the endpoints, by id or all of them (by kind, then name)
class Directory
{
public:
    virtual ~Directory() = default;
    virtual const Device *device(std::uint64_t id) const = 0;
    virtual const Endpoint *endpoint(std::uint64_t id) const = 0;
    virtual std::vector<const Device *> devices() const = 0;
    virtual std::vector<const Endpoint *> endpoints() const = 0;
};

// What can also be changed. Only what was made by hand can be: a refusal is `false` (or 0 for an id), and nothing changed.
class Store : public Directory
{
public:
    // The endpoint that has the same key when there is one (its id), else a new one. 0: it cannot be made (not valid, or a kind that is
    // never made by hand: OSCQuery servers are found, DMX outputs are the application's, timecode is a device)
    virtual std::uint64_t addEndpoint(Endpoint endpoint) = 0;
    // Replaces an endpoint made by hand (its id and its kind stay)
    virtual bool setEndpoint(const Endpoint &endpoint) = 0;
    // The devices patched on it lose that patch
    virtual void removeEndpoint(std::uint64_t id) = 0;
    // Replaces a device made by hand (its id and its kind stay). False: no such device, or its patches do not hold (`patchProblem`)
    virtual bool setDevice(const Device &device) = 0;
    virtual void removeDevice(std::uint64_t id) = 0;
};

// A Store over a Registry, with no transport: what `Devices` does to the registry, and nothing else
class RegistryStore : public Store
{
public:
    explicit RegistryStore(Registry &registry) : m_registry(registry) {}

    const Device *device(std::uint64_t id) const override { return m_registry.findDevice(id); }
    const Endpoint *endpoint(std::uint64_t id) const override { return m_registry.findEndpoint(id); }
    std::vector<const Device *> devices() const override { return m_registry.devices(); }
    std::vector<const Endpoint *> endpoints() const override { return m_registry.endpoints(); }

    std::uint64_t addEndpoint(Endpoint endpoint) override;
    bool setEndpoint(const Endpoint &endpoint) override;
    void removeEndpoint(std::uint64_t id) override;
    bool setDevice(const Device &device) override;
    void removeDevice(std::uint64_t id) override;

private:
    Registry &m_registry;
};

} // namespace pxs::core::device
