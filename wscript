#!/usr/bin/env python
#
# waf build script for the IV Infusion Timer Pebble watchapp.
#

import os

NAME = 'IV Infusion Timer'


def options(ctx):
    ctx.load('pebble_sdk')


def configure(ctx):
    ctx.load('pebble_sdk')


def build(ctx):
    ctx.load('pebble_sdk')
    ctx.pbl_program(source=ctx.path.ant_glob(['src/**/*.c']),
                    assets=ctx.path.ant_glob(['resources/**/*']))
