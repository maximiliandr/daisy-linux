#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run as root on an idle Daisy test boot with a dedicated USB charger.
# Use a fresh boot with no other thermal emulation. Keep the phone in sight.
# Only CPU0's reported temperature changes. Battery readings stay live.
set -eu

fail() {
    echo "INCONCLUSIVE: $*" >&2
    exit 1
}

b=/sys/class/power_supply/qcom-battery
u=/sys/class/power_supply/qcom-smbchg-usb
c= z=
for dev in /sys/class/thermal/cooling_device*; do
    if [ "$(cat "$dev/type")" = daisy-charger ]; then c=$dev; break; fi
done
for dev in /sys/class/thermal/thermal_zone*; do
    if [ "$(cat "$dev/type")" = cpu0-thermal ]; then z=$dev; break; fi
done
[ -n "$c" ] && [ "$(cat "$c/max_state")" = 2 ] || fail 'charger cooling device missing'
[ -n "$z" ] && [ -w "$z/emul_temp" ] && [ "$(cat "$z/policy")" = step_wise ] || fail 'need CPU0 thermal emulation and step_wise'
[ "$(cat "$z/trip_point_0_type")" = passive ] && [ "$(cat "$z/trip_point_0_temp")" = 80000 ] &&
    [ "$(cat "$z/trip_point_1_type")" = critical ] && [ "$(cat "$z/trip_point_1_temp")" = 100000 ] || fail 'unexpected CPU0 trips'
[ "$(cat "$z/temp")" -lt 60000 ] || fail 'CPU already warm'
[ "$(cat "$b/capacity")" -ge 20 ] || fail 'battery low'
[ "$(cat "$u/constant_charge_current_max")" = 1000000 ] || fail 'unexpected battery rating'
limits="$(cat "$b/temp_min") $(cat "$b/temp_max") $(cat "$b/temp_alert_min") $(cat "$b/temp_alert_max")"
echo "JEITA soft/hard dC: $limits; source: $(cat "$u/usb_type"); input uA: $(cat "$u/input_current_limit")"
[ "$limits" = '150 400 50 450' ] || fail 'JEITA threshold readback'

measure() {
    phase=$1
    expected=$2
    sleep 6
    for n in 1 2 3; do
        temp=$(cat "$b/temp")
        net=$(cat "$b/current_now")
        fcc=$(cat "$u/constant_charge_current")
        status=$(cat "$u/status")
        state=$(cat "$c/cur_state")
        echo "phase=$phase cpu0_mC=$(cat "$z/temp") state=$state temp_dC=$temp fcc_uA=$fcc net_uA=$net status=$status"
        [ "$temp" -ge 180 ] && [ "$temp" -le 370 ] || fail 'battery outside normal test window'
        [ "$state" = "$expected" ] && [ "$(cat "$u/online")" = 1 ] || fail 'unexpected cooling state or power loss'
        case "$(cat "$u/usb_type")" in *'[DCP]'*|*'[CDP]'*) ;; *) fail 'need a dedicated or charging port' ;; esac
        case "$phase" in
            baseline|recovered)
                [ "$fcc" = 1000000 ] && [ "$status" = Charging ] &&
                    [ "$net" -ge 700000 ] && [ "$net" -le 1050000 ] || fail 'need sustained charging above 700 mA' ;;
            reduced)
                [ "$fcc" = 500000 ] && [ "$status" = Charging ] &&
                    [ "$net" -gt 50000 ] && [ "$net" -le 550000 ] || fail '500 mA limit not confirmed' ;;
            stopped)
                case "$status" in 'Not charging'|Discharging) ;; *) fail 'stop not confirmed' ;; esac
                [ "$net" -le 50000 ] || fail 'battery still charging' ;;
        esac
        sleep 2
    done
}

measure baseline 0
trap 'echo 0 > "$z/emul_temp"' EXIT
trap 'exit 1' HUP INT TERM
# Two rising samples above the passive trip ask step_wise for states 1 and 2.
echo 81000 > "$z/emul_temp"
measure reduced 1
echo 82000 > "$z/emul_temp"
measure stopped 2
echo 0 > "$z/emul_temp"
trap - EXIT HUP INT TERM
measure recovered 0
echo 'PASS: JEITA readback and governor-driven current reduction, stop and recovery.'
