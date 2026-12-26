import 'package:flutter_app/smoke/desktop_smoke.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  test('a normal start has nothing to do with the test of the package', () {
    expect(DesktopSmoke.wanted, isFalse);
  });
}
