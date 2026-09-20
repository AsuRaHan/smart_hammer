import os
for t in ['done.py']:
    try: os.remove(t); print('removed', t)
    except OSError: print('skipped', t)
print('root .py:', [f for f in os.listdir('.') if f.endswith('.py')] or 'NONE')
