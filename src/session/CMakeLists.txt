target_sources(ihslib PRIVATE
        session.c
        packet.c
        frame.c
        window.c
        frame_crypto.c
        input_mark.c
        frame_stats.c
        callbacks.c
        activity.c
        retransmission.c)
add_subdirectory(channels)