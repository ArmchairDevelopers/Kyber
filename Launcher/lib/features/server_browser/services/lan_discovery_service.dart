import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:logging/logging.dart';

const int kLanDiscoveryPort = 25202;
const String _kLanDiscoveryMagic = 'KYBER_LAN_V1';
const Duration _kBroadcastInterval = Duration(seconds: 2);
const Duration _kServerTimeout = Duration(seconds: 8);

class DiscoveredLanServer {
  const DiscoveredLanServer({
    required this.ip,
    required this.port,
    required this.name,
    required this.map,
    required this.mode,
    required this.playerCount,
    required this.maxPlayers,
    required this.hasPassword,
    required this.lastSeen,
  });

  final String ip;
  final int port;
  final String name;
  final String map;
  final String mode;
  final int playerCount;
  final int maxPlayers;
  final bool hasPassword;
  final DateTime lastSeen;

  String get key => '$ip:$port';
}

class LanDiscoveryService {
  final _logger = Logger('lan_discovery');
  final _controller = StreamController<List<DiscoveredLanServer>>.broadcast();
  final Map<String, DiscoveredLanServer> _servers = {};

  RawDatagramSocket? _listenSocket;
  RawDatagramSocket? _sendSocket;
  Timer? _broadcastTimer;
  Timer? _pruneTimer;
  Map<String, dynamic>? _hostedPayload;
  bool _started = false;

  Stream<List<DiscoveredLanServer>> get stream => _controller.stream;

  List<DiscoveredLanServer> get servers {
    final list = _servers.values.toList()
      ..sort((a, b) => a.name.toLowerCase().compareTo(b.name.toLowerCase()));
    return List.unmodifiable(list);
  }

  Future<void> start() async {
    if (_started) {
      return;
    }
    _started = true;

    try {
      _listenSocket = await RawDatagramSocket.bind(
        InternetAddress.anyIPv4,
        kLanDiscoveryPort,
        reuseAddress: true,
      );
      _listenSocket!.broadcastEnabled = true;
      _listenSocket!.listen(
        _onSocketEvent,
        onError: (Object e) => _logger.fine('LAN discovery listen error: $e'),
      );
    } catch (e) {
      _logger.warning('Could not bind LAN discovery listener on UDP $kLanDiscoveryPort: $e');
    }

    try {
      _sendSocket = await RawDatagramSocket.bind(InternetAddress.anyIPv4, 0);
      _sendSocket!.broadcastEnabled = true;
    } catch (e) {
      _logger.warning('Could not create LAN discovery sender socket: $e');
    }

    _pruneTimer = Timer.periodic(const Duration(seconds: 2), (_) => _prune());
    _broadcastTimer = Timer.periodic(_kBroadcastInterval, (_) => _broadcast());
  }

  void updateHostedServer({
    required String name,
    required String map,
    required String mode,
    required int playerCount,
    required int maxPlayers,
    required bool hasPassword,
    int port = 25200,
  }) {
    _hostedPayload = {
      'magic': _kLanDiscoveryMagic,
      'name': name.isEmpty ? 'LAN Server' : name,
      'map': map,
      'mode': mode,
      'players': playerCount,
      'maxPlayers': maxPlayers,
      'port': port,
      'hasPassword': hasPassword,
    };
    _broadcast();
  }

  void clearHostedServer() {
    _hostedPayload = null;
  }

  void _broadcast() {
    final payload = _hostedPayload;
    final socket = _sendSocket;
    if (payload == null || socket == null) {
      return;
    }

    try {
      final bytes = utf8.encode(jsonEncode(payload));
      socket.send(
        bytes,
        InternetAddress('255.255.255.255'),
        kLanDiscoveryPort,
      );
    } catch (e) {
      _logger.fine('LAN broadcast send failed: $e');
    }
  }

  void _onSocketEvent(RawSocketEvent event) {
    if (event != RawSocketEvent.read) {
      return;
    }

    final datagram = _listenSocket?.receive();
    if (datagram == null) {
      return;
    }

    try {
      final decoded = jsonDecode(utf8.decode(datagram.data));
      if (decoded is! Map<String, dynamic>) {
        return;
      }
      if (decoded['magic'] != _kLanDiscoveryMagic) {
        return;
      }

      final port = (decoded['port'] as num?)?.toInt() ?? 25200;
      if (port < 1 || port > 65535) {
        return;
      }

      final server = DiscoveredLanServer(
        ip: datagram.address.address,
        port: port,
        name: (decoded['name'] as String?)?.trim().isNotEmpty == true
            ? (decoded['name'] as String).trim()
            : 'LAN Server',
        map: (decoded['map'] as String?) ?? '',
        mode: (decoded['mode'] as String?) ?? '',
        playerCount: (decoded['players'] as num?)?.toInt() ?? 0,
        maxPlayers: (decoded['maxPlayers'] as num?)?.toInt() ?? 40,
        hasPassword: decoded['hasPassword'] as bool? ?? false,
        lastSeen: DateTime.now(),
      );

      _servers[server.key] = server;
      _emit();
    } catch (_) {
      // Ignore malformed packets from unrelated LAN traffic.
    }
  }

  void _prune() {
    if (_servers.isEmpty) {
      return;
    }

    final now = DateTime.now();
    final before = _servers.length;
    _servers.removeWhere(
      (_, server) => now.difference(server.lastSeen) > _kServerTimeout,
    );
    if (_servers.length != before) {
      _emit();
    }
  }

  void _emit() {
    if (!_controller.isClosed) {
      _controller.add(servers);
    }
  }

  Future<void> dispose() async {
    _broadcastTimer?.cancel();
    _pruneTimer?.cancel();
    _listenSocket?.close();
    _sendSocket?.close();
    await _controller.close();
  }
}
