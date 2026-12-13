"""Exercise the EMO-Dot physical touch path below the injected LVGL pointer."""
from pathlib import Path
import subprocess
import tempfile
import unittest


class PanelTouch(unittest.TestCase):
    def test_controller_reports(self):
        fixture = r"""
#include <assert.h>
#include <stddef.h>
#include "panel_filter.h"

static int x, y;
static panel_filter_t f;
static int point(uint32_t ms, uint32_t pulse, unsigned n, unsigned event, int px, int py)
{
    uint8_t report[]={n, (event<<6)|(px>>8),px,py>>8,py};
    return panel_sample(&f, ms, pulse, report, &x, &y);
}
int main(void)
{
    // A spike or repeated I2C reads of one interrupt cannot tap or wake.
    assert(point(1,1,1,0,150,160)==PANEL_PENDING);
    assert(point(17,1,1,0,150,160)==PANEL_PENDING);
    assert(point(33,2,0,1,150,160)==PANEL_UP);
    assert(point(50,3,1,2,90,200)==PANEL_PENDING);
    assert(point(66,4,1,1,90,200)==PANEL_UP);
    assert(point(80,5,1,0,90,200)==PANEL_PENDING);
    assert(point(82,6,1,2,91,201)==PANEL_PENDING);
    assert(point(180,7,1,2,91,201)==PANEL_BAD);
    // A pending contact cannot survive a bus error or a jump.
    assert(point(200,8,1,0,0,160)==PANEL_PENDING);
    assert(panel_sample(&f,216,9,NULL,&x,&y)==PANEL_BAD);
    assert(point(260,10,1,0,110,315)==PANEL_PENDING);
    assert(point(276,11,1,2,270,150)==PANEL_BAD);
    assert(point(300,12,0x11,0,150,150)==PANEL_BAD);
    assert(point(316,13,1,3,150,150)==PANEL_BAD);
    assert(point(332,14,1,0,360,150)==PANEL_BAD);
    assert(point(348,15,1,0,150,511)==PANEL_BAD);
    // A legitimate first observation may already be a Contact. Retain its
    // exact origin, then use the confirming position for the swipe.
    assert(point(400,16,1,2,41,177)==PANEL_PENDING);
    assert(point(416,18,1,2,81,173)==PANEL_DOWN);
    assert(x==41 && y==177 && f.x==81 && f.y==173);
    assert(point(432,19,1,2,110,175)==PANEL_DOWN && x==110);
    assert(panel_sample(&f,448,20,NULL,&x,&y)==PANEL_DOWN && x==110);
    assert(point(464,21,1,2,138,172)==PANEL_DOWN && y==172);
    assert(panel_sample(&f,480,22,NULL,&x,&y)==PANEL_DOWN);
    assert(panel_sample(&f,496,23,NULL,&x,&y)==PANEL_BAD);
    assert(point(512,24,0,1,0,0)==PANEL_UP);
    // A stalled controller must never turn a tap into a long press.
    assert(point(550,25,1,0,50,165)==PANEL_PENDING);
    assert(point(566,26,1,2,51,165)==PANEL_DOWN);
    assert(point(582,26,1,2,51,165)==PANEL_DOWN);
    assert(point(662,26,1,2,51,165)==PANEL_BAD);
    // Real holds keep producing pulses. A later large jump must cancel.
    assert(point(690,27,1,0,50,165)==PANEL_PENDING);
    for (int i=1; i<=75; ++i)
        assert(point(690+16*i,27+i,1,2,50,165)==PANEL_DOWN);
    assert(point(1906,103,1,2,305,175)==PANEL_BAD);
    // Two real taps at the same place including through tick rollover.
    for (int i=0; i<2; ++i) {
        uint32_t t=UINT32_MAX-7u+150u*i;
        assert(point(t,25+4*i,1,0,185,318)==PANEL_PENDING);
        assert(point(t+16,27+4*i,1,2,185,318)==PANEL_DOWN);
        assert(point(t+32,28+4*i,0,1,185,318)==PANEL_UP);
    }
    return 0;
}
"""
        include = Path(__file__).resolve().parents[1] / "boards/emodot"
        with tempfile.TemporaryDirectory() as directory:
            test = Path(directory) / "touch"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I",
                            str(include), "-x", "c", "-", "-o", str(test)],
                           input=fixture, text=True, check=True)
            subprocess.run([str(test)], check=True)
