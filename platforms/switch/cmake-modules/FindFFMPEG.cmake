set(FFMPEG_FOUND TRUE)
set(FFMPEG_INCLUDE_DIRS "$ENV{DEVKITPRO}/portlibs/switch/include")
set(FFMPEG_LIBRARIES
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libavfilter.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libavformat.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libavcodec.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libswscale.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libswresample.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libpostproc.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libavutil.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libdav1d.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libass.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libharfbuzz.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libfribidi.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libfreetype.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libbz2.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libpng16.a"
    "$ENV{DEVKITPRO}/portlibs/switch/lib/libz.a"
    m
)
