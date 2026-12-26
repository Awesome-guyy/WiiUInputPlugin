# Everything needed to build the plugin: the Wii U toolchain plus the plugin library (WUPS)
FROM devkitpro/devkitppc:20261102

COPY --from=ghcr.io/wiiu-env/wiiupluginsystem:20260503 /artifacts $DEVKITPRO

WORKDIR /project
