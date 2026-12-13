# Universal Weather Node - WeeWX 5 extension installer
# Copyright (c) 2024 Gerhard Massenbichler. MIT License.
from weecfg.extension import ExtensionInstaller


def loader():
    return UWNInstaller()


class UWNInstaller(ExtensionInstaller):
    def __init__(self):
        super(UWNInstaller, self).__init__(
            version='1.0.0',
            name='uwn',
            description='Driver for the Universal Weather Node: live packets and archive records with backfill.',
            author='Gerhard Massenbichler',
            author_email='',
            files=[('bin/user', ['bin/user/uwn.py'])])
