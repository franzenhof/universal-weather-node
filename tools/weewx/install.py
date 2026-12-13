# Universal Weather Node - WeeWX 5 extension installer
# Copyright (c) 2024 Gerhard Massenbichler. MIT License.
import importlib.util
import os
from io import StringIO

import configobj
from weecfg.extension import ExtensionInstaller


def _stanza():
    # the [UWN] section lives in the driver (CONF_STANZA): one text for both
    # `weectl extension install` and `weectl station reconfigure`. Install runs
    # this file from the zip (driver in bin/user/), uninstall from the copy in
    # <user root>/installer/uwn/ (driver two levels up).
    here = os.path.dirname(os.path.abspath(__file__))
    path = os.path.join(here, 'bin', 'user', 'uwn.py')
    if not os.path.exists(path):
        path = os.path.join(here, os.pardir, os.pardir, 'uwn.py')
    spec = importlib.util.spec_from_file_location('uwn_install', path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod.CONF_STANZA


def loader():
    return UWNInstaller()


class UWNInstaller(ExtensionInstaller):
    def __init__(self):
        super(UWNInstaller, self).__init__(
            version='1.0.1',
            name='uwn',
            description='Driver for the Universal Weather Node: live packets and archive records with backfill.',
            author='Gerhard Massenbichler',
            author_email='',
            files=[('bin/user', ['bin/user/uwn.py'])],
            config=configobj.ConfigObj(StringIO(_stanza())))
