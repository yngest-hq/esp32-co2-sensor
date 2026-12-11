# Copyright 2026 The yngest Authors
# SPDX-License-Identifier: Apache-2.0
# main sees every component in the build, so the yngest component resolves under whatever
# folder or registry name it has (local checkout or yngest/yngest from the registry).
idf_component_register(
    SRCS "main.c" "scd4x.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES "device_root.crt"
)
