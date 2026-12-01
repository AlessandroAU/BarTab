#pragma once
#include "fleet/cache.hpp"
#include <httplib.h>
#include "fleet/peer.hpp"
#include <random>
#include <charconv>

namespace usage::fleet {
inline void configure_http(httplib::Server& http, Cache& cache) {
    http.set_accept_handler([](socket_t socket) { return local_connection(socket); });
    http.new_task_queue = [] { return new httplib::ThreadPool(4, 16, 64); };
    http.set_read_timeout(5, 0);
    http.set_write_timeout(10, 0);
    http.set_payload_max_length(max_snapshot);
    // One running API can be discovered over several IPv4 and IPv6 addresses.
    // This process-lifetime identifier lets the dashboard count it once.
    std::random_device random;
    const auto instance = std::to_string(random()) + "-" + std::to_string(random());
    http.set_default_headers({{"Cache-Control", "no-store"}, {"X-BarTab-Instance", instance}});
    http.set_pre_routing_handler([](const httplib::Request& req, httplib::Response& res) {
        if (req.method == "GET" || req.method == "HEAD")
            return httplib::Server::HandlerResponse::Unhandled;
        res.status = 405;
        res.set_header("Allow", "GET, HEAD");
        return httplib::Server::HandlerResponse::Handled;
    });
    auto get = [&cache](const httplib::Request& req, httplib::Response& res) {
        const auto found = req.path_params.find("id");
        auto data = cache.read(found == req.path_params.end() ? "" : found->second);
        if (data.is_null())
            res.status = 404;
        else
            res.set_content(data.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                            "application/json");
    };
    http.Get("/v1/usage", get);
    http.Get("/v1/users/:id/usage", get);
    http.Get("/v1/users/:id/history", [&cache](const httplib::Request& req, httplib::Response& res) {
        const auto value = req.has_param("after") ? req.get_param_value("after") : "0";
        std::int64_t after{};
        const auto end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, after);
        if (parsed.ec != std::errc{} || parsed.ptr != end || after < 0) {
            res.status = 400;
            return;
        }
        const auto page = cache.history_page(req.path_params.at("id"), after);
        if (page.is_null())
            res.status = 404;
        else
            res.set_content(page.dump(), "application/json");
    });
}
} // namespace usage::fleet
