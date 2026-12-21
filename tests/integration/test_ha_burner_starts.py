"""Pin the HA-only physical ignition counter and dashboard wiring."""
from pathlib import Path
import unittest
import yaml

ROOT = Path(__file__).resolve().parents[2]


class BurnerStartsTest(unittest.TestCase):
    def test_counts_only_observed_off_to_on_ignitions(self):
        package = yaml.safe_load((ROOT / 'home-assistant/ha-burner-starts.yaml').read_text(encoding='utf-8-sig'))
        automation, = package['automation']
        trigger, = automation['triggers']
        self.assertEqual(trigger, {
            'trigger': 'state',
            'entity_id': 'binary_sensor.korridor_diy_thermostat_burner_active',
            'from': 'off', 'to': 'on',
        })
        action, = automation['actions']
        self.assertEqual(action['action'], 'counter.increment')
        self.assertEqual(action['target']['entity_id'], 'counter.ion_burner_starts_total')
        self.assertTrue(package['counter']['ion_burner_starts_total']['restore'])
        self.assertEqual(package['counter']['ion_burner_starts_total']['step'], 1)

    def test_daily_and_total_counters_link_to_dashboard(self):
        package = yaml.safe_load((ROOT / 'home-assistant/ha-burner-starts.yaml').read_text(encoding='utf-8-sig'))
        total, = package['template'][0]['sensor']
        self.assertEqual(total['state_class'], 'total_increasing')
        self.assertIn('counter.ion_burner_starts_total', total['state'])
        meter = package['utility_meter']['ion_burner_starts_today']
        self.assertEqual(meter['source'], 'sensor.ion_burner_starts_total')
        self.assertEqual(meter['cycle'], 'daily')
        self.assertFalse(meter['periodically_resetting'])
        dashboard = yaml.safe_load((ROOT / 'home-assistant/ha-dashboard-mushroom.yaml').read_text(encoding='utf-8'))
        entities = {card.get('entity') for section in dashboard['views'][0]['sections'] for card in section['cards']}
        self.assertIn('sensor.ion_burner_starts_today', entities)
        self.assertIn('sensor.ion_burner_starts_total', entities)


if __name__ == '__main__':
    unittest.main()
