-- Rabbit Tape for the VIC-20 (T350). Written for this project (TREX) from the behaviour of VICE's src/vic20/cart/rabbit.c (GPL v2 or later); no code of it is used.
-- 2 KB ROM: the first KB shows at I/O-2 ($9800-$9BFF), the second at I/O-3 ($9C00-$9FFF), reads only. The memory expansion stays.
library ieee;
use ieee.std_logic_1164.all;

entity rabbit is
  port (
    en       : in  std_logic;
    bus_addr : in  std_logic_vector(15 downto 0);
    sel_io2  : in  std_logic;
    sel_io3  : in  std_logic;
    rom      : out std_logic;
    addr     : out std_logic_vector(20 downto 0)
  );
end entity;

architecture rtl of rabbit is
begin
  rom  <= en and (sel_io2 or sel_io3);
  addr <= "0000000000" & sel_io3 & bus_addr(9 downto 0);
end architecture;
