import 'dart:async';
import 'dart:io';

import 'package:fluent_ui/fluent_ui.dart';
import 'package:flutter/material.dart' as mt;
import 'package:flutter/services.dart';
import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:go_router/go_router.dart';
import 'package:kyber_launcher/core/config/colors.dart';
import 'package:kyber_launcher/core/services/app_settings.dart';
import 'package:kyber_launcher/core/services/notification_service.dart';
import 'package:kyber_launcher/features/kyber/providers/kyber_status_cubit.dart';
import 'package:kyber_launcher/features/maxima/models/maxima_game_instance.dart';
import 'package:kyber_launcher/features/maxima/services/maxima_instance_service.dart';
import 'package:kyber_launcher/features/server_browser/models/server_entry.dart';
import 'package:kyber_launcher/features/server_browser/widgets/server_info_box/server_info_box.dart';
import 'package:kyber_launcher/features/server_host/providers/host_search_cubit.dart';
import 'package:kyber_launcher/features/server_host/widgets/create_server/map_rotation_page.dart';
import 'package:kyber_launcher/features/server_host/widgets/create_server/mod_collection_selector.dart';
import 'package:kyber_launcher/features/server_host/widgets/hosting_default_card.dart';
import 'package:kyber_launcher/features/server_host/widgets/settings_box/server_settings_box.dart';
import 'package:kyber_launcher/features/server_moderation/providers/moderation_cubit.dart';
import 'package:kyber_launcher/features/server_moderation/providers/moderation_servers_cubit.dart';
import 'package:kyber_launcher/features/server_moderation/screens/moderation_server_list.dart';
import 'package:kyber_launcher/features/server_moderation/screens/server_moderation.dart';
import 'package:kyber_launcher/features/tutorial/models/tutorials/server_host_tutorial.dart';
import 'package:kyber_launcher/injection_container.dart';
import 'package:kyber_launcher/gen/assets.gen.dart';
import 'package:kyber_launcher/gen/fonts.gen.dart';
import 'package:kyber_launcher/shared/ui/buttons/button.dart';
import 'package:kyber_launcher/shared/ui/elements/kyber_input.dart';
import 'package:kyber_launcher/shared/ui/elements/kyber_tab_bar.dart';
import 'package:kyber_launcher/shared/ui/layout/bordered_content.dart';
import 'package:logging/logging.dart';

class ServerHost extends StatefulWidget {
  const ServerHost({super.key, this.initialPage, this.lanMode = false});

  final int? initialPage;
  final bool lanMode;

  @override
  State<ServerHost> createState() => _ServerHostState();
}

final TextEditingController searchController = TextEditingController();

class _ServerHostState extends State<ServerHost> {
  late int _currentPage;
  bool showClose = false;
  bool createServer = false;
  bool _initializedMode = false;
  bool _showLanCreateOverride = false;

  @override
  void initState() {
    _currentPage = widget.initialPage ?? 0;
    createServer = widget.lanMode;
    super.initState();
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    if (_initializedMode) {
      return;
    }
    _initializedMode = true;
    _syncMode(widget.lanMode);
  }

  @override
  void didUpdateWidget(covariant ServerHost oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (oldWidget.lanMode != widget.lanMode) {
      _currentPage = widget.initialPage ?? 0;
      _showLanCreateOverride = false;
      createServer = widget.lanMode;
      _syncMode(widget.lanMode);
    }
  }

  void _syncMode(bool lanMode) {
    final moderationCubit = context.read<ModerationCubit>();
    moderationCubit.setLanMode(lanMode);

    if (lanMode) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (!mounted) {
          return;
        }
        final status = context.read<KyberStatusCubit>().state;
        if (status is KyberStatusHosting && status.serverState.id.isEmpty) {
          setState(() => createServer = false);
          context.read<ModerationCubit>().selectLocalServer();
        } else if (status is KyberStatusHosting) {
          // Server actually came up online; open its online moderation
          // view instead of forcing the LAN view onto it.
          setState(() => createServer = false);
          context.read<ModerationCubit>().setLanMode(false);
          context.read<ModerationCubit>().selectServer(
            serverId: status.serverState.id,
          );
        }
      });
    }
  }

  Future<void> _stopLanServer() async {
    if (!sl.isRegistered<MaximaGameInstance>()) {
      return;
    }

    final instance = sl.get<MaximaGameInstance>();
    try {
      Process.killPid(instance.pid);
    } catch (_) {}

    await sl.get<MaximaInstanceService>().removeInstance(instance);
    if (sl.isRegistered<MaximaGameInstance>()) {
      sl.unregister<MaximaGameInstance>();
    }

    if (!mounted) {
      return;
    }

    context.read<ModerationCubit>().unloadServer();
    setState(() {
      _showLanCreateOverride = false;
      createServer = true;
    });
  }

  @override
  Widget build(BuildContext context) {
    final moderationState = context.watch<ModerationCubit>().state;
    final kyberStatus = context.watch<KyberStatusCubit>().state;
    // While a LAN server is running, show it as a card (like an entry in
    // the created-servers list) instead of falling back to the create page
    // or the online server list after closing the moderation view.
    final showLanCard =
        widget.lanMode &&
        !moderationState.selected &&
        !_showLanCreateOverride &&
        kyberStatus is KyberStatusHosting &&
        kyberStatus.serverState.id.isEmpty;
    final showCreate =
        !showLanCard &&
        (createServer || (widget.lanMode && !moderationState.selected));

    return BlocListener<KyberStatusCubit, KyberStatusState>(
      listenWhen: (previous, current) =>
          (previous is! KyberStatusHosting && current is KyberStatusHosting) ||
          (previous is KyberStatusHosting && current is! KyberStatusHosting) ||
          (previous is KyberStatusHosting &&
              current is KyberStatusHosting &&
              previous.serverState.id != current.serverState.id),
      listener: (context, state) {
        if (state is KyberStatusHosting) {
          Logger(
            'server_host',
          ).info('Detected hosting status (${state.serverState.id})');
          if (widget.lanMode && state.serverState.id.isEmpty) {
            setState(() {
              createServer = false;
              _showLanCreateOverride = false;
            });
            context.read<ModerationCubit>().selectLocalServer();
          } else if (widget.lanMode) {
            // The module came up in online mode despite a LAN launch (its
            // KYBER_ONLINE_MODE env var did not reach the game process,
            // e.g. EA App was already running). Switch this page to online
            // moderation for the server that actually started and warn, so
            // LAN clients are not silently kicked for a missing token.
            setState(() {
              createServer = false;
              _showLanCreateOverride = false;
            });
            NotificationService.warning(
              message:
                  'Server started in ONLINE mode instead of LAN. '
                  'Stop it and relaunch via LAN SERVER if you meant LAN.',
            );
            context.read<ModerationCubit>().setLanMode(false);
            context.read<ModerationCubit>().selectServer(
              serverId: state.serverState.id,
            );
          } else if (state.serverState.id.isNotEmpty) {
            setState(() {
              createServer = false;
              _showLanCreateOverride = false;
            });
            context.read<ModerationCubit>().selectServer(
              serverId: state.serverState.id,
            );
          }
        } else {
          context.read<ModerationCubit>().unloadServer();
          if (widget.lanMode) {
            setState(() => createServer = true);
          }
        }
      },
      child: Row(
        children: [
          Expanded(
            flex: 6,
            child: BorderedContent(
              overlappingBorder:
                  !showCreate && !moderationState.selected,
              header: BlocBuilder<ModerationCubit, ModerationServerState>(
                builder: (context, state) {
                  return Row(
                    children: [
                      if (!showCreate && !state.selected && !showLanCard) ...[
                        KyberButton(
                          icon: const Icon(mt.Icons.add),
                          text: 'NEW',
                          onPressed: () {
                            setState(() => createServer = true);
                          },
                        ),
                        const SizedBox(width: 15),
                        KyberButton(
                          icon: const Icon(mt.Icons.lan),
                          text: 'LAN SERVER',
                          onPressed: () {
                            context.go('/server_host?lan=1');
                          },
                        ),
                        const SizedBox(width: 15),
                        SizedBox(
                          width: 80,
                          child: KyberTabBar(
                            tabs: [
                              SizedBox(
                                height: 17,
                                child: Assets.icons.kblSwap.svg(
                                  color: kWhiteColor,
                                ),
                              ),
                              SizedBox(
                                height: 17,
                                child: Assets.icons.kblFilter.svg(
                                  color: kWhiteColor,
                                ),
                              ),
                            ],
                            onChanged: (value) {
                              if (value == 0) {
                                context
                                    .read<ModerationServersCubit>()
                                    .loadServers();
                              }
                            },
                            selectedIndex: -1,
                          ),
                        ),
                        const SizedBox(width: 15),
                      ],
                      if (state.selected) ...[
                        SizedBox(
                          width: 250,
                          child: KyberTabBar(
                            tabs: const [
                              Text('MODERATE'),
                              Text('MANAGE'),
                            ],
                            onChanged: (selectedIndex) {
                              context.read<HostSearchCubit>().clear();
                              setState(
                                () => _currentPage = selectedIndex,
                              );
                            },
                            selectedIndex: _currentPage,
                          ),
                        ),
                        const SizedBox(width: 15),
                      ],
                      if (showCreate) ...[
                        SizedBox(
                          width: 250,
                          child: KyberTabBar(
                            tabs: const [
                              Text('ROTATION'),
                              Text('MODS'),
                            ],
                            onChanged: (selectedIndex) {
                              context.read<HostSearchCubit>().clear();
                              setState(
                                () => _currentPage = selectedIndex,
                              );
                              if (selectedIndex == 2 && !widget.lanMode) {
                                context
                                    .read<ModerationServersCubit>()
                                    .loadServers();
                              }
                              /*showKyberDialog(
                                          context: context,
                                          builder: (_) => BlocProvider.value(
                                            value: context.read<HostSearchCubit>(),
                                            child: LoadMapDialog(),
                                          ),
                                        );*/
                            },
                            selectedIndex: _currentPage == 1 ? 1 : 0,
                          ),
                        ),
                        const SizedBox(width: 15),
                      ],
                      Expanded(
                        child: KyberInput(
                          placeholder: 'Search ...',
                          controller: searchController,
                          onChanged: context
                              .read<HostSearchCubit>()
                              .addSearchQuery,
                        ),
                      ),
                      if (widget.lanMode || createServer || state.selected) ...[
                        const SizedBox(width: 15),
                        SizedBox(
                          height: 33,
                          width: 33,
                          child: KyberTabBar(
                            onChanged: (index) {
                              setState(() => _currentPage = 0);
                              if (state.selected) {
                                context
                                    .read<ModerationCubit>()
                                    .unloadServer();
                                if (widget.lanMode) {
                                  setState(() => createServer = true);
                                }
                              } else if (widget.lanMode &&
                                  _showLanCreateOverride) {
                                setState(() => _showLanCreateOverride = false);
                              } else if (widget.lanMode) {
                                context.read<ModerationCubit>().setLanMode(
                                  false,
                                );
                                context.go('/server_host');
                              } else {
                                setState(() => createServer = false);
                              }
                            },
                            selectedIndex: -1,
                            tabs: const [
                              Icon(mt.Icons.close),
                            ],
                          ),
                        ),
                      ],
                    ],
                  );
                },
              ),
              divider: showCreate || moderationState.selected,
              content: BlocBuilder<ModerationCubit, ModerationServerState>(
                builder: (context, state) {
                  if (showLanCard) {
                    final serverState =
                        (kyberStatus as KyberStatusHosting).serverState;
                    return _LanServerCard(
                      serverName: Preferences.hostServer.name,
                      map: serverState.levelSetup.map,
                      mode: serverState.levelSetup.mode,
                      playerCount: serverState.playerList.length,
                      onOpen: () {
                        setState(() => _showLanCreateOverride = false);
                        context.read<ModerationCubit>().selectLocalServer();
                      },
                      onConfigure: () =>
                          setState(() => _showLanCreateOverride = true),
                      onStop: () => unawaited(_stopLanServer()),
                    );
                  }

                  if (showCreate) {
                    return [
                      const MapRotationPage(),
                      const ModCollectionSelector(),
                    ][_currentPage == 1 ? 1 : 0];
                  }

                  if (state.selected) {
                    return ServerModeration(
                      selectedPage: _currentPage,
                    );
                  }

                  if (widget.lanMode) {
                    return const MapRotationPage();
                  }

                  return const ModerationServerList();
                },
              ),
            ),
          ),
          const SizedBox(width: 15),
          Expanded(
            flex: 3,
            child: BlocBuilder<ModerationCubit, ModerationServerState>(
              builder: (context, state) {
                if (showCreate || state.selected) {
                  return ServerSettingsBox(
                    key: ServerHostTutorial.serverSettingsKey,
                  );
                }

                if (state.server != null) {
                  return ServerInfoBox(
                    server: SingleServer(server: state.server!),
                    moderationMode: true,
                    onClose: () =>
                        context.read<ModerationCubit>().unloadServer(),
                    onServerSelected: () =>
                        context.read<ModerationCubit>().selectServer(),
                  );
                }

                return const HostingDefaultCard();
              },
            ),
          ),
        ],
      ),
    );
  }
}

/// Card shown in the Host tab while a LAN server is running but not
/// selected (e.g. after closing the moderation view), so the running
/// server stays visible and manageable instead of apparently vanishing
/// into the create page or the online server list.
class _LanServerCard extends StatefulWidget {
  const _LanServerCard({
    required this.serverName,
    required this.map,
    required this.mode,
    required this.playerCount,
    required this.onOpen,
    required this.onConfigure,
    required this.onStop,
  });

  final String serverName;
  final String map;
  final String mode;
  final int playerCount;
  final VoidCallback onOpen;
  final VoidCallback onConfigure;
  final VoidCallback onStop;

  @override
  State<_LanServerCard> createState() => _LanServerCardState();
}

class _LanServerCardState extends State<_LanServerCard> {
  List<String> _localIps = const [];

  @override
  void initState() {
    super.initState();
    unawaited(_loadLocalIps());
  }

  Future<void> _loadLocalIps() async {
    try {
      final interfaces = await NetworkInterface.list(
        type: InternetAddressType.IPv4,
        includeLoopback: false,
      );
      final ips = interfaces
          .expand((i) => i.addresses)
          .map((a) => a.address)
          .toList();
      if (mounted) {
        setState(() => _localIps = ips);
      }
    } catch (_) {}
  }

  @override
  Widget build(BuildContext context) {
    final ipText = _localIps.isEmpty ? 'UNKNOWN' : '${_localIps.first}:25200';
    return Padding(
      padding: const EdgeInsets.all(20),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(
            'LAN SERVER (RUNNING)',
            style: TextStyle(
              fontFamily: FontFamily.battlefrontUI,
              fontSize: 14,
              color: kActiveColor,
              fontWeight: FontWeight.bold,
            ),
          ),
          const SizedBox(height: 10),
          Text(
            (widget.serverName.isEmpty ? 'LAN Server' : widget.serverName)
                .toUpperCase(),
            style: const TextStyle(
              fontFamily: FontFamily.battlefrontUI,
              fontSize: 22,
              fontWeight: FontWeight.bold,
              color: kWhiteColor,
            ),
          ),
          const SizedBox(height: 12),
          Text(
            'ADDRESS: $ipText',
            style: const TextStyle(
              fontFamily: FontFamily.battlefrontUI,
              fontSize: 15,
              color: kWhiteColor,
            ),
          ),
          const SizedBox(height: 4),
          Text(
            'MAP: ${widget.map.isEmpty ? 'LOADING...' : widget.map}',
            style: const TextStyle(
              fontFamily: FontFamily.battlefrontUI,
              fontSize: 15,
              color: kInactiveColor,
            ),
          ),
          Text(
            'MODE: ${widget.mode.isEmpty ? '-' : widget.mode}',
            style: const TextStyle(
              fontFamily: FontFamily.battlefrontUI,
              fontSize: 15,
              color: kInactiveColor,
            ),
          ),
          Text(
            'PLAYERS: ${widget.playerCount}',
            style: const TextStyle(
              fontFamily: FontFamily.battlefrontUI,
              fontSize: 15,
              color: kInactiveColor,
            ),
          ),
          const SizedBox(height: 20),
          Wrap(
            spacing: 12,
            runSpacing: 10,
            children: [
              KyberButton(text: 'OPEN SERVER', onPressed: widget.onOpen),
              if (_localIps.isNotEmpty)
                KyberButton(
                  text: 'COPY IP',
                  onPressed: () {
                    Clipboard.setData(ClipboardData(text: _localIps.first));
                    NotificationService.info(
                      message: 'Copied ${_localIps.first} to clipboard',
                    );
                  },
                ),
              KyberButton(
                text: 'CONFIGURE / NEW SETUP',
                onPressed: widget.onConfigure,
              ),
              KyberButton(text: 'STOP SERVER', onPressed: widget.onStop),
            ],
          ),
        ],
      ),
    );
  }
}
