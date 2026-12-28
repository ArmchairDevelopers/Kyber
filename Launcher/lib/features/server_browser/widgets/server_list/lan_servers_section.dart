import 'dart:async';

import 'package:fluent_ui/fluent_ui.dart';
import 'package:flutter/material.dart' as mt;
import 'package:kyber/kyber.dart';
import 'package:kyber_launcher/core/config/colors.dart';
import 'package:kyber_launcher/core/routing/app_router.dart';
import 'package:kyber_launcher/features/maxima/helper/maxima_helper.dart';
import 'package:kyber_launcher/features/server_browser/services/lan_discovery_service.dart';
import 'package:kyber_launcher/gen/fonts.gen.dart';
import 'package:kyber_launcher/injection_container.dart';
import 'package:kyber_launcher/shared/ui/buttons/button.dart';
import 'package:kyber_launcher/shared/ui/dialog/kyber_dialog.dart';
import 'package:kyber_launcher/shared/ui/elements/kyber_input.dart';

class LanServersSection extends StatelessWidget {
  const LanServersSection({super.key});

  Future<void> _joinServer(
    BuildContext context,
    DiscoveredLanServer server,
  ) async {
    var password = '';
    if (server.hasPassword) {
      final entered = await showKyberDialog<String?>(
        context: context,
        builder: (_) => _LanPasswordDialog(serverName: server.name),
      );
      if (entered == null) {
        return;
      }
      password = entered;
    }

    final rootContext = navigatorKey.currentContext;
    if (rootContext == null || !rootContext.mounted) {
      return;
    }

    unawaited(
      MaximaHelper.requestGameLaunch(
        rootContext,
        initializeRequest: InitializeRequest(
          joinServer: JoinServerRequest(
            type: JoinServerType.DIRECT,
            ip: server.ip,
            port: server.port,
            spectate: false,
            joinToken: password,
          ),
        ),
        lanMode: true,
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    if (!sl.isRegistered<LanDiscoveryService>()) {
      return const SizedBox.shrink();
    }

    final service = sl.get<LanDiscoveryService>();
    return StreamBuilder<List<DiscoveredLanServer>>(
      initialData: service.servers,
      stream: service.stream,
      builder: (context, snapshot) {
        final servers = snapshot.data ?? const [];
        if (servers.isEmpty) {
          return const SizedBox.shrink();
        }

        return Container(
          margin: const EdgeInsets.only(bottom: 12),
          padding: const EdgeInsets.all(12),
          decoration: BoxDecoration(
            color: Colors.black.withOpacity(0.45),
            border: Border.all(color: kActiveColor.withOpacity(0.7), width: 1.5),
            borderRadius: BorderRadius.circular(kDefaultInnerBorderRadius),
          ),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            mainAxisSize: MainAxisSize.min,
            children: [
              Row(
                children: [
                  Icon(mt.Icons.lan, size: 16, color: kActiveColor),
                  const SizedBox(width: 8),
                  Text(
                    'LOCAL NETWORK (LAN)',
                    style: TextStyle(
                      fontFamily: FontFamily.battlefrontUI,
                      fontWeight: FontWeight.bold,
                      fontSize: 14,
                      color: kActiveColor,
                    ),
                  ),
                ],
              ),
              const SizedBox(height: 8),
              for (var i = 0; i < servers.length; i++) ...[
                if (i > 0)
                  Container(
                    height: 1,
                    margin: const EdgeInsets.symmetric(vertical: 6),
                    color: decoColor,
                  ),
                _LanServerRow(
                  server: servers[i],
                  onJoin: () => unawaited(_joinServer(context, servers[i])),
                ),
              ],
            ],
          ),
        );
      },
    );
  }
}

class _LanServerRow extends StatelessWidget {
  const _LanServerRow({
    required this.server,
    required this.onJoin,
  });

  final DiscoveredLanServer server;
  final VoidCallback onJoin;

  @override
  Widget build(BuildContext context) {
    final mapLabel = server.map.isEmpty ? 'LOADING...' : server.map;
    final modeLabel = server.mode.isEmpty ? '' : ' • ${server.mode}';

    return Row(
      children: [
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Row(
                children: [
                  Flexible(
                    child: Text(
                      server.name.toUpperCase(),
                      overflow: TextOverflow.ellipsis,
                      style: const TextStyle(
                        fontFamily: FontFamily.battlefrontUI,
                        fontWeight: FontWeight.bold,
                        fontSize: 16,
                        color: kWhiteColor,
                      ),
                    ),
                  ),
                  if (server.hasPassword) ...[
                    const SizedBox(width: 6),
                    const Icon(mt.Icons.lock, size: 14, color: kInactiveColor),
                  ],
                ],
              ),
              const SizedBox(height: 2),
              Text(
                '$mapLabel$modeLabel  •  ${server.ip}:${server.port}',
                overflow: TextOverflow.ellipsis,
                style: const TextStyle(
                  fontFamily: FontFamily.battlefrontUI,
                  fontSize: 12,
                  color: kInactiveColor,
                ),
              ),
            ],
          ),
        ),
        const SizedBox(width: 12),
        Text(
          '${server.playerCount}/${server.maxPlayers}',
          style: const TextStyle(
            fontFamily: FontFamily.battlefrontUI,
            fontWeight: FontWeight.bold,
            fontSize: 15,
            color: kWhiteColor,
          ),
        ),
        const SizedBox(width: 12),
        SizedBox(
          height: 32,
          child: KyberButton(
            text: 'JOIN',
            onPressed: onJoin,
          ),
        ),
      ],
    );
  }
}

class _LanPasswordDialog extends StatefulWidget {
  const _LanPasswordDialog({required this.serverName});

  final String serverName;

  @override
  State<_LanPasswordDialog> createState() => _LanPasswordDialogState();
}

class _LanPasswordDialogState extends State<_LanPasswordDialog> {
  String _password = '';

  @override
  Widget build(BuildContext context) {
    return KyberContentDialog(
      title: Text('JOIN ${widget.serverName}'.toUpperCase()),
      constraints: const BoxConstraints(maxWidth: 460, maxHeight: 260),
      content: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          const Text('SERVER PASSWORD'),
          const SizedBox(height: 6),
          KyberInput(
            initialValue: _password,
            placeholder: 'Enter LAN server password',
            isSensitive: true,
            onChanged: (value) => _password = value,
          ),
        ],
      ),
      actions: [
        KyberButton(
          text: 'CANCEL',
          onPressed: () => Navigator.of(context).pop(),
        ),
        KyberButton(
          text: 'JOIN',
          onPressed: () => Navigator.of(context).pop(_password.trim()),
        ),
      ],
    );
  }
}
