import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

void main() => runApp(const HexNovaApp());

class HexNovaApp extends StatelessWidget {
  const HexNovaApp({super.key});

  @override
  Widget build(BuildContext context) => MaterialApp(
        title: 'Nova',
        debugShowCheckedModeBanner: false,
        theme: ThemeData.dark(useMaterial3: true).copyWith(
          scaffoldBackgroundColor: const Color(0xff111517),
          colorScheme: const ColorScheme.dark(primary: Color(0xffff7048), surface: Color(0xff111517)),
        ),
        home: const NovaShell(),
      );
}

class NovaShell extends StatefulWidget {
  const NovaShell({super.key});
  @override
  State<NovaShell> createState() => _NovaShellState();
}

class _NovaShellState extends State<NovaShell> {
  @override
  Widget build(BuildContext context) => Scaffold(
        body: SafeArea(
          top: true,
          child: AndroidView(
            viewType: 'nova/hex_customiser',
            creationParams: const <String, dynamic>{},
            creationParamsCodec: const StandardMessageCodec(),
          ),
        ),
      );
}
