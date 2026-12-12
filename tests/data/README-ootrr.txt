ootrr-schema-0.9.1.json: `ootrr settings-dump --compact` of OOTRR v0.9.1 (the kit's pin, tools/release/kit/hookshot/OOTRR.txt:
windows=OOTRR-0.9.1-windows-x64-portable.zip, sha256 d1e7cf2b5ccda0368161f5dc36ce2e7ae25d701d108360af1889575ef0ae9090), as printed, unchanged.
Read by tests/hookshot/rando_schema_test.cpp (design-rando-settings-menu-0143 phase 1). Made again with the pin move.

ootrr-encode-request.txt: the request coop_rando_tool.cpp sends `ootrr serve --stdio` for the encode of
{"enemy_health":125,"open_forest":"open"}, byte for byte (CRLF line ends; kept as bytes by .gitattributes), with the fixed
token CoopFixtureToken0123456789abcdef. tests/hookshot/rando_tool_test.cpp checks Request() makes these bytes;
tools/rando/check_presets.py sends them to the pinned OOTRR (OOTRR_STDIO_TOKEN set to that token) and wants
OOTRR1-AMAQAJQBAETQCAJTAEAU4AICNEAQA3QC7IAYOAIBABQKQ back.
