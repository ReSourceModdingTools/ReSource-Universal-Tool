"""Compact receipts; authoritative geometry remains in the hashed native files."""


def physics_summary(report):
    summary = {key: value for key, value in report.items() if key not in ('groups', 'surfaces')}
    if 'surfaces' in report:
        summary['surfaces'] = []
        for surface in report['surfaces']:
            item = {key: value for key, value in surface.items() if key != 'ledges'}
            ledges = surface.get('ledges', [])
            item['convex_ledges'] = len(ledges)
            item['vertices'] = sum(len(row['vertices']) for row in ledges)
            item['triangles'] = sum(len(row['triangles']) for row in ledges)
            summary['surfaces'].append(item)
    if 'groups' in report:
        summary['groups'] = []
        for group in report['groups']:
            item = {key: value for key, value in group.items() if key != 'solids'}
            solids = group.get('solids', [])
            item['convex_solids'] = len(solids)
            item['vertices'] = sum(len(row['vertices']) for row in solids)
            item['faces'] = sum(len(row['sides']) for row in solids)
            summary['groups'].append(item)
    summary['geometry_detail'] = 'retained in the hashed PHY payload; inspect-physics exposes full topology'
    return summary
