import unittest
from afw_replacement_dependencies import analyze, access


class Dependencies(unittest.TestCase):
    def test_cross_frame_read_and_partial_write(self):
        rows = [dict(event='native_targets', slots=[dict(kind=0, target=1, resource=10)]),
                dict(event='state', id=1, kind='compute', cs={'bindings': [{'type': 4, 'view': {'resource': 10}}]}),
                dict(event='state', id=2, kind='compute', cs={'bindings': [{'type': 2, 'view': {'resource': 10}}, {'type': 4, 'view': {'resource': 20}}]}),
                dict(event='command', phase=3, frame=1, state=1),
                dict(event='resource_operation', phase=3, frame=1, operation='CopySubresourceRegion', source=30, destination=10),
                dict(event='command', phase=3, frame=2, state=2)]
        result = analyze(rows, {(0, 1)})
        self.assertFalse(result['authorizedForReplacement'])
        self.assertEqual(result['dependencies'][0]['source']['resource'], 10)
        self.assertEqual(result['dependencies'][0]['first']['frame'], 2)

    def test_readonly_depth_and_extra_stage(self):
        reads, writes, unknown = access(dict(kind='raster', ps=None, outputs=[],
            depth={'resource': 5, 'descriptor': [45, 3, 3]}, depthStencil={'depthEnabled': True, 'depthWriteMask': 1},
            gs={'identity': 'missing'}))
        self.assertEqual(reads, {5})
        self.assertFalse(writes)
        self.assertTrue(unknown)

    def test_executable_binding_declarations(self):
        reads, writes, unknown = access(dict(kind='compute', cs={'bindings': [
            dict(type=None, bindingClass='shader_resource', view={'resource': 10}),
            dict(type=None, bindingClass='unordered_access', view={'resource': 20})]}))
        self.assertEqual(reads, {10, 20})
        self.assertEqual(writes, {20})
        self.assertFalse(unknown)

    def test_copy_carries_dependency(self):
        rows = [dict(event='native_targets', slots=[dict(kind=0, target=1, resource=10)]),
                dict(event='state', id=1, kind='compute', cs={'bindings': [{'type': 4, 'view': {'resource': 10}}]}),
                dict(event='command', phase=3, frame=1, state=1),
                dict(event='resource_operation', phase=3, frame=1, operation='CopyResource', source=10, destination=20),
                dict(event='resource_operation', phase=3, frame=2, operation='Map', mapType=1, destination=20)]
        result = analyze(rows, {(0, 1)})
        self.assertEqual([e['kind'] for e in result['dependencies']],
                         ['transfer_requires_private_source', 'native_cpu_read_of_private_version'])


if __name__ == '__main__':
    unittest.main()
