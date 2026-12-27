# Local cJSON changes

The upstream baseline is cJSON v1.7.19. `cJSON-source.json` records the original
download URLs and upstream hashes, not the hashes of the modified sources.

BBM message sequences and event cursors can exceed IEEE-754's exact integer
range. The local changes preserve a parsed integer's canonical decimal spelling
in the existing number item's `valuestring`, and reproduce it when printing or
duplicating the value. Existing item allocation, deletion and structure layout
are retained. `cJSON_CreateInt64` and `cJSON_GetInt64` provide exact signed 64-bit
construction and extraction. Changing a number clears the saved spelling;
numeric comparison uses exact integers when both values fit that representation.
Noninteger finite values retain upstream floating-point behavior.

The number parser also enforces JSON's grammar: leading zeroes, missing fraction
digits and malformed exponents are rejected. The shared `bc_parse_json` boundary
adds complete-input, UTF-8, duplicate-key, embedded-NUL and structural limits.
These changes are exercised by `tests/native/common_test.c` and the engine's
large-sequence/cursor contracts. Local source hashes are in the build receipts.
