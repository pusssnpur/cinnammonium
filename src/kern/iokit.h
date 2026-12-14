#pragma once

#include "profile/profile.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace cinna::kern::iokit {

using PropertyValue = std::variant<uint64_t, std::string, std::vector<uint8_t>, bool>;

struct IOService {
    uint64_t entry_id = 0;
    std::string name;
    std::string class_name;
    std::vector<std::string> super_classes;
    std::unordered_map<std::string, PropertyValue> properties;

    bool conforms_to(const std::string& cls) const;
};

struct ExternalMethodArgs {
    uint32_t selector = 0;
    std::vector<uint64_t> scalar_in;
    std::vector<uint8_t>  struct_in;
    std::vector<uint64_t> scalar_out;
    std::vector<uint8_t>  struct_out;
};

class UserClient {
public:
    virtual ~UserClient() = default;
    virtual const char* service_class() const = 0;
    virtual int32_t external_method(ExternalMethodArgs& args) = 0;
};

// DeviceTree-driven IOKit Registry covering watchOS, iOS, iPadOS, and macOS.
class IOKitRegistry {
public:
    void populate_for_profile(const profile::DeviceProfile& prof);

    uint64_t register_service(IOService svc);
    std::shared_ptr<IOService> find_matching(const std::string& class_name) const;
    std::vector<std::shared_ptr<IOService>> find_all_matching(const std::string& class_name) const;
    std::shared_ptr<IOService> find_by_id(uint64_t entry_id) const;

    using ClientFactory = std::function<std::shared_ptr<UserClient>(const IOService&)>;
    void register_client_factory(const std::string& class_name, ClientFactory factory);
    std::shared_ptr<UserClient> open_user_client(const std::string& class_name);

    size_t service_count() const;

private:
    mutable std::mutex mu_;
    uint64_t next_id_ = 0x100000100ULL;
    std::vector<std::shared_ptr<IOService>> services_;
    std::unordered_map<std::string, ClientFactory> factories_;
};

} // namespace cinna::kern::iokit
