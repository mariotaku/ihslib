ihs_add_test(packet_conn_read_write packet_conn_read_write.c)
ihs_add_test(packet_ping_resp packet_ping_resp.c)
ihs_add_test(packet_generation packet_generation.c)
ihs_add_test(packet_timestamp test_packet_timestamp.c)
ihs_add_test(ip_address test_ip_address.c)

ihs_add_test(window test_window.c)
target_link_libraries(ihstest_window PRIVATE ihs-test-session)

ihs_add_test(message_limits test_message_limits.c)
target_link_libraries(ihstest_message_limits PRIVATE ihs-test-session)

ihs_add_test(timer test_timer.c)
ihs_add_test(disconnect_destroy test_disconnect_destroy.c)
target_link_libraries(ihstest_disconnect_destroy PRIVATE ihs-test-session)

ihs_add_test(activity test_activity.c)
target_link_libraries(ihstest_activity PRIVATE ihs-test-session)

ihs_add_test(silent_host test_silent_host.c)
target_link_libraries(ihstest_silent_host PRIVATE ihs-test-session)

ihs_add_test(video_control test_video_control.c)
target_link_libraries(ihstest_video_control PRIVATE ihs-test-session)

ihs_add_test(stream_limits test_stream_limits.c)
target_link_libraries(ihstest_stream_limits PRIVATE ihs-test-session)

ihs_add_test(control_keyboard test_control_keyboard.c)
target_link_libraries(ihstest_control_keyboard PRIVATE ihs-test-session)

ihs_add_test(control_hid test_control_hid.c)
target_link_libraries(ihstest_control_hid PRIVATE ihs-test-session)

ihs_add_test(hid_device_list test_hid_device_list.c)
target_link_libraries("${IHSTEST_TARGET}" PRIVATE ihs-test-session)

ihs_add_test(frame_stats test_frame_stats.c)

ihs_add_test(host_clock test_host_clock.c)

ihs_add_test(input_mark test_input_mark.c)
target_link_libraries(ihstest_input_mark PRIVATE ihs-test-session)

ihs_add_test(input_mouse test_input_mouse.c)
target_link_libraries(ihstest_input_mouse PRIVATE ihs-test-session)

ihs_add_test(input_touch test_input_touch.c)
target_link_libraries(ihstest_input_touch PRIVATE ihs-test-session)

ihs_add_test(packets_window test_packets_window.c)

ihs_add_test(data_channel test_data_channel.c)
target_link_libraries(ihstest_data_channel PRIVATE ihs-test-session)

add_subdirectory(video)
ihs_add_test(retransmission test_retransmission.c)
target_link_libraries("${IHSTEST_TARGET}" PRIVATE ihs-test-session)

ihs_add_test(control_ack test_control_ack.c)
target_link_libraries("${IHSTEST_TARGET}" PRIVATE ihs-test-session)
