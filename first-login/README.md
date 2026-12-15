# Daisy first-login PIN

On a clean install the owner selects and confirms a 6–12 digit PIN on the phone. The greeter then opens the normal Phrog login for account `user`. The shipped account has UID 10000 and a locked password field. The initial setup service requires both the locked first-login state and a root-owned pending marker. Installing the [package](stage.sh) over an existing system does not create that state.

The GTK keypad runs as the greeter. The [broker](broker.py) checks the connecting local UID, validates the requested PIN and sends it to the system password tool on standard input. A lock serializes setup requests. The broker synchronizes the password change before removing the marker and can complete an interrupted setup on the next boot.

The [ARM64 integration test](test-isolated.py) exercises the broker in a disposable rootfs. The [graphical test](test-screen.py) runs in headless Phoc. Both English and Russian were checked against the installed r8 image, including a mismatched PIN followed by successful confirmation. The owner previously reached the desktop on the r7 hardware reference. Hardware acceptance of r8 is pending.
