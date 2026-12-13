"""Exercise the on-device ADC time window without a board or SD card."""
from pathlib import Path
import subprocess
import tempfile
import unittest


class BatteryWindow(unittest.TestCase):
    def test_usb_change_and_missing_samples(self):
        fixture = r"""
#include <assert.h>
#include "battery_window.h"
int main(void)
{
    battery_window_t s = {0};
    assert(battery_estimate(battery_sample(&s,0,0,true))==-1);
    for (int i=0; i<10; ++i)
        assert(battery_estimate(battery_sample(&s,1000*i,2225,true))==25);
    // The 25 → 6 → low trace must not show a cliff on the first reading.
    assert(battery_estimate(battery_sample(&s,10000,2168,false))==23);
    assert(battery_sample(&s,10010,2100,false)==2219 && s.detached==1);
    assert(battery_estimate(battery_sample(&s,11000,2140,false))==20);
    for(int i=12; i<=18; ++i) battery_sample(&s,1000*i,2140,false);
    assert(s.detached==9);
    assert(battery_estimate(battery_sample(&s,19000,2140,false))==0 && s.detached==10);
    assert(battery_sample(&s,22000,4095,true)==-1 && !s.detached);
    assert(battery_estimate(battery_sample(&s,40000,2451,false))==100);
    assert(s.count==1 && s.detached==1);
    assert(battery_estimate(battery_sample(&s,41000,2449,true))==100 && !s.detached);
    return 0;
}
"""
        include = Path(__file__).resolve().parents[1] / "boards/emodot"
        with tempfile.TemporaryDirectory() as directory:
            test = Path(directory) / "gauge"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I",
                            str(include), "-x", "c", "-", "-o", str(test)],
                           input=fixture, text=True, check=True)
            subprocess.run([str(test)], check=True)
