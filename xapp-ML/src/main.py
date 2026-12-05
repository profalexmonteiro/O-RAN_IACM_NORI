# Imports dos arquivos locais
from .custom_xapp import XappMl


def launchXapp():
    """
    Ponto de entrada chamado pelo Dockerfile do xApp.
    """
    xapp_instance = XappMl()
    xapp_instance.start()


if __name__ == "__main__":
    launchXapp()
