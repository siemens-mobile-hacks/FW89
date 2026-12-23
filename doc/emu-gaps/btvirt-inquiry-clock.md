# A second Bluetooth search can fail at once: two clocks

Seen 2026-12-23 in `bluetooth_files_test.py --audio sbc` on a busy host, with and without FW89's
controller sleep (3 of 16 and 1 of 16 runs).

The BRF6150 model ends an inquiry after 1.28 s times its length on the phone's clock
(`inquiry_timer`) and drops btvirt's own Inquiry Complete. btvirt times the same inquiry on the
host's clock. When the phone's clock runs ahead, FW89's next Inquiry reaches btvirt while its first
is still running (inference; the event itself is logged). btvirt accepts the command and then
sends Inquiry Complete with status 0x0C (Command Disallowed), which the model passes on.

FW89 logs `bluetooth: inquiry ended len 1 status 0x0c`. It used to stop Bluetooth with error -5, for
any inquiry the controller ends with an error. Since 2026-12-23 it repeats the search after 1.5 s, up to
three times, and Bluetooth stays on. The gap itself is still there.

Expected: the model cancels btvirt's inquiry when its own timer ends it, as it already does when the
number of responses is reached.
