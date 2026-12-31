// Included before every file that uses nlohmann::json (see CMakeLists.txt).
// NAM reads model files with unchecked lookups; in a release build a missing key
// would be undefined behaviour. This turns it into an exception we can report.
#pragma once
#ifdef __cplusplus
 #include <stdexcept>
 #define JSON_ASSERT(x) do { if (! (x)) throw std::runtime_error ("Not a valid NAM file"); } while (false)
#endif
