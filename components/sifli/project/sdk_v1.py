# SPDX-License-Identifier: Apache-2.0
"""Version 1 of the pinned SiFli SCons → IDF link interface."""

import hashlib
import json
import os
from pathlib import Path

import building
from SCons.Script import Action
from SCons.Script import Alias
from SCons.Script import Dir
from SCons.Script import File


def prepare(env, objs):
    if building.GetDepend('RT_USING_LWIP'):
        # Reserve 0..31 for the SDK's DFS descriptors, including standard I/O.
        env.Append(CPPDEFINES=['LWIP_SOCKET_OFFSET=32'])
        if building.GetDepend('RT_LWIP_NETIF_LOOPBACK'):
            env.Prepend(CPPPATH=[os.path.abspath('lwip_loopback')])
    archives = []
    if building.GetDepend('AIC_WLAN_AIC8800D40N'):
        # Match the official driver's MAX_AP_COUNT for a complete scan batch.
        env.Append(CPPDEFINES=['RT_WLAN_SCAN_CACHE_NUM=64'])
        for group in building.Projects:
            if group['name'] == 'aic8800_rtos':
                wlan_allocator = os.path.abspath('aic/include/radio_alloc.h').replace('\\', '/')
                log_header = os.path.abspath('aic/src/wlan_log_override.h').replace(chr(92), '/')
                group['LOCAL_CCFLAGS'] = (
                    group.get('LOCAL_CCFLAGS', '')
                    + ' -O2 -include "'
                    + wlan_allocator
                    + '" -include "'
                    + log_header
                    + '"'
                )
                # Driver-private usb_def.h must not shadow CherryUSB's header.
                driver_root = os.path.normcase(os.path.abspath(group['path'])) + os.sep
                private_paths = [
                    path
                    for path in group.get('CPPPATH', [])
                    if os.path.normcase(os.path.abspath(path)).startswith(driver_root)
                ]
                shared_defines = {
                    str(value)
                    for other in building.Projects
                    if other is not group
                    for value in other.get('CPPDEFINES', [])
                }
                private_defines = [value for value in group.get('CPPDEFINES', []) if str(value) not in shared_defines]
                env.Replace(
                    CPPPATH=[path for path in env.get('CPPPATH', []) if path not in private_paths],
                    CPPDEFINES=[value for value in env.get('CPPDEFINES', []) if value not in private_defines],
                )
                group['CPPPATH'] = [path for path in group.get('CPPPATH', []) if path not in private_paths]
                group['CPPDEFINES'] = [value for value in group.get('CPPDEFINES', []) if value not in private_defines]
                group['LOCAL_CPPPATH'] = group.get('LOCAL_CPPPATH', []) + private_paths
                group['LOCAL_CPPDEFINES'] = group.get('LOCAL_CPPDEFINES', []) + private_defines
                # The SDK package contains tracked .o files beside absolute sources.
                # Build this board's objects in its output directory instead.
                variant = os.path.join(env['build_dir'], 'official-d40n')
                env.VariantDir(variant, group['path'], duplicate=0)
                rebased = {
                    source: env.File(os.path.join(variant, os.path.relpath(source.abspath, group['path'])))
                    for source in group['src']
                }
                # The board powers the radio only after loading the WLAN setting.
                # Omit the SDK init hook which pulses PDN during RT board init.
                boot_power = next((node for node in group['src'] if node.name == 'platform_init.c'), None)
                if not boot_power:
                    raise RuntimeError('SDK interface v1: unexpected AIC power hook. Check the pinned SDK.')

                def rebase_driver_sources(nodes):
                    return [
                        rebase_driver_sources(node) if isinstance(node, list) else rebased.get(node, node)
                        for node in nodes
                        if node != boot_power
                    ]

                objs = rebase_driver_sources(objs)
                group['src'] = [rebased[source] for source in group['src'] if source != boot_power]
                archives = [env.File(str(lib)) for lib in Path(group['path'], 'lib').glob('*.a')]
                break
        else:
            raise RuntimeError('Missing SDK AIC driver')
    return objs, archives


def export_platform(env, out, objs, archives):
    # Let SDK apply group-local compiler options. Only request the inputs to
    # its link node, leaving the actual application link to CMake.
    building._sdk_size_registered = True
    building.DoBuilding(str(out / 'main.elf'), objs)
    objects = list(env['target'][0].sources)
    script = out / 'link_copy.lds'

    def export_inputs(target, source, env):
        def save(path, text):
            path = Path(path)
            if not path.exists() or path.read_text() != text:
                path.write_text(text)

        flags = ['-isystem"' + Path(Dir(d).abspath).as_posix() + '"' for d in env['CPPPATH']]
        flags += env.subst('$_CPPDEFFLAGS').replace('"', '\\"').split()
        save('sdk.rsp', '\n'.join(flags))
        net = [
            flag
            for flag in flags
            if any(
                part in flag
                for part in (
                    '/rtthread/include',
                    '/components/finsh',
                    '/components/drivers/include',
                    '/components/net/lwip/',
                    '/components/net/netdev/',
                    '/components/libc/',
                    '/build_sf32',
                    '-DHAVE_CCONFIG_H',
                    '-DRT_USING_NEWLIB',
                )
            )
        ]
        # IDF v2 discovers Kconfigs before resolving the link graph. Only the
        # SDK profile knows the actual socket capacity and loopback support.
        if building.GetDepend('RT_USING_LWIP'):
            sockets = int(building.GetDepend('RT_MEMP_NUM_NETCONN'))
            if sockets <= 0:
                raise RuntimeError('Missing SDK lwIP netconn capacity')
            net.append(f'-DCONFIG_LWIP_MAX_SOCKETS={sockets}')
        if building.GetDepend('RT_LWIP_NETIF_LOOPBACK'):
            net.append('-DCONFIG_LWIP_NETIF_LOOPBACK=1')
            net.insert(0, '-isystem"' + Path('lwip_loopback').resolve().as_posix() + '"')
        save('net.rsp', '\n'.join(net))
        args = [
            '-Wl,--no-wchar-size-warning,--gc-sections,-u,Reset_Handler',
            '-eentry',
            '-specs=nosys.specs',
            '-T"' + script.resolve().as_posix() + '"',
        ]
        args += ['"' + Path(obj.abspath).as_posix() + '"' for obj in objects]
        args += ['-L"' + Path(Dir(d).abspath).as_posix() + '"' for d in env['LIBPATH']]
        args += [flag for flag in env.subst('$LINKFLAGS').split() if '--wrap=' in flag]
        args += ['-Wl,--start-group', env.subst('$LINKFLAGS_POST $_LIBFLAGS'), '-Wl,--end-group']
        save('link.rsp', '\n'.join(args))
        digest = hashlib.sha256(Path('link.rsp').read_bytes())
        for item in source:
            digest.update(Path(item.abspath).read_bytes())
        manifest = {
            'version': 1,
            'board': os.environ['SF_BOARD'],
            'features': os.environ['SF_FEATURES'].split('-'),
            'objects': [Path(node.abspath).as_posix() for node in objects],
            'archives': [Path(node.abspath).as_posix() for node in archives],
            'libraries': env.subst('$LINKFLAGS_POST $_LIBFLAGS'),
            'script': script.resolve().as_posix(),
            'responses': {
                name: hashlib.sha256(Path(name).read_bytes()).hexdigest() for name in ('sdk.rsp', 'net.rsp', 'link.rsp')
            },
            'link_digest': digest.hexdigest(),
        }
        save('platform.json', json.dumps(manifest, indent=2, sort_keys=True) + '\n')
        save('platform.sha256', manifest['link_digest'])

    outputs = env.Command(
        ['platform.json', 'platform.sha256', 'sdk.rsp', 'net.rsp', 'link.rsp'],
        objects + [str(script)] + archives,
        Action(export_inputs, 'Exporting SiFli SDK link inputs'),
    )
    env.Depends(outputs, [File('SConstruct'), File('sdk_v1.py'), File('proj.conf')])
    Alias('platform', outputs)
