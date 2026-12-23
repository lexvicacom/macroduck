#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace duckdb {
class ExtensionLoader;
} // namespace duckdb

namespace macroduck {

struct SqlChunk {
	const char *name;
	const std::uint8_t *data;
	std::size_t size;
};

struct RegisterOptions {
	std::string description;
	bool dedicated_schema = false;
};

void RegisterSqlMacros(duckdb::ExtensionLoader &loader,
                       const SqlChunk *chunks,
                       std::size_t chunk_count,
                       const RegisterOptions &options = {});

} // namespace macroduck
