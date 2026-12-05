from setuptools import setup, find_packages
import os


def read(fname):
    return open(os.path.join(os.path.dirname(__file__), fname)).read()


setup(
    name='xappfocused',
    version='0.0.1',
    packages=find_packages(),
    url='https://github.com/LABORA-INF-UFG/xapp-nori/',
    license='Apache 2.0',
    description="Focused CCO (xapp-Focused) xApp for NORI/nori-cmf",
    author='Daniel Campos',
    author_email='danielcampossilva@inf.ufg.br',
    python_requires='>=3.8',
    install_requires=["ricxappframe>=3.2.0, <3.3.0"],
    entry_points={"console_scripts": ["run-xapp-entrypoint.py=src.main:launchXapp"]},
)
